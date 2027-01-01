#include "Relocate.h"
#include "library/Animation.h"
#include "library/Content.h"
#include "library/Recycle.h"

#include <QFileInfo>
#include <QScopeGuard>
#include <QStorageInfo>
#include <QTemporaryFile>

namespace
{
QList<Location> inventory(Database &db, const Root &root)
{
    if (!Query(db, R"(SELECT 1 FROM library_root r JOIN scan_run s ON s.root_id=r.id
        WHERE r.id=? AND path=? AND identity=? AND state<>'scanning')", root.id, root.path, root.identity).next())
    {
        throw std::runtime_error("目录已变化或正在扫描。");
    }
    QList<Location> items;
    Query files(db, R"(SELECT f.id,r.path,r.identity,f.path,f.stamp,'ok',b.sha256,b.width,b.height,b.bytes,-1
        FROM file_location f JOIN library_root r ON r.id=f.root_id JOIN blob_content b ON b.id=f.content_id
        WHERE f.root_id=? AND (EXISTS(SELECT 1 FROM file_ref WHERE file_id=f.id AND active)
            OR EXISTS(SELECT 1 FROM original WHERE file_id=f.id AND content_id=f.content_id)) ORDER BY f.id)", root.id);
    while (files.next())
    {
        items.append(readLocation(files));
    }
    for (const auto &asset : versions(db))
    {
        if (asset.root == root.id)
        {
            items << asset.file;
            if (asset.kind == "ugoira")
            {
                items << Ugoira::table(asset) << Ugoira::cover(asset);
            }
        }
    }
    Query json(db, "SELECT path,hash FROM manifest WHERE root_id=? ORDER BY work_id", root.id);
    while (json.next())
    {
        Location file;
        file.root = root.path;
        file.identity = root.identity;
        file.relative = json.text();
        file.stamp = fileStamp(file.path());
        file.hash = json.text(1);
        file.bytes = -1;
        file.status = "ok";
        items << file;
    }
    return items;
}

void copyFile(const Location &source, const QString &target, ScanControl &control, qint64 &capacity)
{
    const auto bytes = QFileInfo(source.path()).size();
    const auto free = QStorageInfo(QFileInfo(target).absolutePath()).bytesAvailable();
    if ((free >= 0 && bytes > free) || (capacity >= 0 && bytes > capacity))
    {
        throw std::runtime_error("目标剩余空间不足，原件已保留。");
    }
    QFile input(source.path());
    QTemporaryFile stage(target + ".XXXXXX");
    if (!input.open(QIODevice::ReadOnly) || !stage.open())
    {
        throw std::runtime_error("无法读取原件或创建临时文件。");
    }
    while (!input.atEnd())
    {
        if (control.pause)
        {
            return;
        }
        const auto block = input.read(1024 * 1024);
        if (block.isEmpty() || stage.write(block) != block.size())
        {
            throw std::runtime_error("复制失败，请检查磁盘和可用空间。");
        }
    }
    if (!stage.flush() || input.error() != QFile::NoError)
    {
        throw std::runtime_error("未能完整写入文件。");
    }
    stage.close();
    if (fileDigest(stage.fileName()) != source.hash || !source.available() || !stage.rename(target))
    {
        throw std::runtime_error("源文件变化、摘要不符或目标冲突。");
    }
    stage.setAutoRemove(false);
    if (capacity >= 0)
    {
        capacity -= bytes;
    }
}

void rebind(Database &db, const Root &root, const Root &target, const QMap<QString, Location> &copies)
{
    if (Query(db, "SELECT 1 FROM task_run WHERE root_id=? AND phase NOT IN ('done','cancelled')", root.id).next())
    {
        throw std::runtime_error("此目录仍有未完成任务，请先完成或取消任务。");
    }
    for (const auto &asset : versions(db))
    {
        if (asset.root == root.id)
        {
            Query(db, R"(UPDATE media SET stamp=?,details=CASE WHEN kind='ugoira'
                THEN json_set(details,'$.timelineStamp',?,'$.coverStamp',?) ELSE details END WHERE id=?)",
                copies.value(asset.file.relative).stamp, copies.value(Ugoira::table(asset).relative).stamp,
                copies.value(Ugoira::cover(asset).relative).stamp, asset.id).next();
        }
    }
    for (const auto &copy : copies)
    {
        if (!copy.available())
        {
            throw std::runtime_error("目标文件在登记前发生变化。");
        }
        if (copy.id > 0)
        {
            Query(db, "UPDATE file_location SET stamp=?,status='ok' WHERE id=? AND root_id=?",
                copy.stamp, copy.id, root.id).next();
        }
    }
    // 保持根编号、文件编号和所有版本引用不变，避免部分切换共享文件。
    Query(db, "UPDATE library_root SET path=?,identity=? WHERE id=?", target.path, target.identity, root.id).next();
    if (Query(db, "PRAGMA foreign_key_check").next() || Query(db, R"(
        SELECT 1 FROM file_ref x JOIN file_location f ON f.id=x.file_id WHERE f.root_id=? AND x.page>=0
        AND NOT EXISTS(SELECT 1 FROM page WHERE work_id=x.work_id AND page_no=x.page))", root.id).next())
    {
        throw std::runtime_error("目标引用复核失败。");
    }
}
}

QString transferRoot(const QString &database, const Root &source, const Root &target,
    RootAction action, ScanControl &control, qint64 capacity)
{
    Database db(database);
    const bool remap = action == RootAction::Remap;
    const bool move = action == RootAction::Move;
    if (target.identity.isEmpty() || source.identity == target.identity || directoryIdentity(target.path) != target.identity)
    {
        throw std::runtime_error("请选择独立、在线的目标目录。");
    }
    const auto items = inventory(db, source);
    if (items.isEmpty())
    {
        throw std::runtime_error("目录没有可校验的文件。");
    }
    Query(db, R"(INSERT INTO relocation(source,destination,moving,state) VALUES(?,?,?,'running')
        ON CONFLICT DO UPDATE SET state='running' WHERE state<>'running')", source.id, target.path, int(action)).next();
    if (!sqlite3_changes(db.handle()))
    {
        throw std::runtime_error("正在处理此目录。");
    }
    auto cleanup = qScopeGuard([&]()
    {
        try
        {
            Query(db, "UPDATE relocation SET state='paused' WHERE source=? AND destination=? AND moving=?",
                source.id, target.path, int(action)).next();
        }
        catch (...)
        {
            // 异常退出时由下一次启动修正运行状态。
        }
    });
    QMap<QString, Location> copies;
    for (const auto &file : items)
    {
        if (control.pause)
        {
            break;
        }
        if (!remap && (!file.available() || fileDigest(file.path()) != file.hash))
        {
            throw std::runtime_error(("原件不可用或摘要不符 " + file.path()).toStdString());
        }
        Location dest = file;
        dest.root = target.path;
        dest.identity = target.identity;
        if (!remap && !QFileInfo::exists(dest.path()))
        {
            copyFile(file, checkedPath(target, file.relative), control, capacity);
        }
        if (control.pause)
        {
            break;
        }
        dest.stamp = fileStamp(dest.path());
        if (!dest.available() || (dest.bytes >= 0 && QFileInfo(dest.path()).size() != dest.bytes)
            || fileDigest(dest.path()) != dest.hash)
        {
            throw std::runtime_error(("目标内容冲突或校验失败 " + dest.path()).toStdString());
        }
        copies.insert(dest.relative, dest);
        ++control.processed;
    }
    if (control.pause)
    {
        return "已中断，原件保留。选择相同目标可复用已验证文件。";
    }
    Transaction tx(db);
    if (inventory(db, source) != items)
    {
        throw std::runtime_error("复制期间清单已变化，请重新核对。");
    }
    if (move || remap)
    {
        rebind(db, source, target, copies);
    }
    Query(db, "UPDATE relocation SET state='done' WHERE source=? AND destination=? AND moving=?",
        source.id, target.path, int(action)).next();
    tx.commit();
    cleanup.dismiss();
    int retained = 0;
    if (move)
    {
        for (const auto &file : items)
        {
            if (copies.contains(file.relative) && !discardVerifiedCopy(file, copies.take(file.relative)))
            {
                ++retained;
            }
        }
    }
    return QString("已校验 %1 项").arg(items.size())
        + (retained ? QString(" · 有 %1 个旧文件未移除，请人工核对").arg(retained) : QString());
}
