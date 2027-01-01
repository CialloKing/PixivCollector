#include "Inspection.h"
#include "library/Recognition.h"
#include "library/ReadPool.h"
#include "library/Animation.h"
#include "library/Content.h"
#include "scheduler/Tasks.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QtConcurrentMap>

namespace
{
qint64 prepare(Database &db, const Inspection &options)
{
    Transaction tx(db);
    if (Query(db, "SELECT 1 FROM inspection WHERE state='running'").next())
    {
        throw std::runtime_error("已有巡检正在执行。");
    }
    auto run = options.resume;
    if (run)
    {
        Query(db, "UPDATE inspection SET state='running' WHERE id=? AND state='paused'", run).next();
        if (!sqlite3_changes(db.handle()))
        {
            throw std::invalid_argument("找不到已暂停的巡检。");
        }
    }
    else
    {
        Query(db, "INSERT INTO inspection(started,state,deep,manual,rate) VALUES(?,'running',?,?,?)",
            QDateTime::currentSecsSinceEpoch(), options.deep, options.manual, options.rate).next();
        run = sqlite3_last_insert_rowid(db.handle());
        if (options.retry)
        {
            Query(db, R"(
                INSERT INTO inspection_item(run,kind,item,work,page)
                SELECT ?,CASE WHEN kind='orphan' THEN 'root' ELSE kind END,item,work,page
                FROM inspection_item WHERE id=? AND status NOT IN ('','ok')
                AND kind IN ('file','json','media','page','root','orphan'))",
                run, options.retry).next();
            if (!sqlite3_changes(db.handle()))
            {
                throw std::invalid_argument("请选择可重试的检查项。");
            }
        }
        else
        {
            Query(db, R"(
                INSERT INTO inspection_item(run,kind,item,work,page)
                SELECT ?1,'root',id,0,-1 FROM library_root
                UNION ALL SELECT ?1,'file',id,work_id,coalesce(page_no,-1) FROM file_location
                WHERE EXISTS(SELECT 1 FROM file_ref WHERE file_id=file_location.id AND active)
                UNION ALL SELECT ?1,'media',id,work_id,page FROM media WHERE kind<>'export'
                UNION ALL SELECT ?1,'json',work_id,work_id,-1 FROM manifest
                UNION ALL SELECT DISTINCT ?1,'json',w.id,w.id,-1 FROM task_page p JOIN work w
                  ON w.site='pixiv' AND w.external_id=p.pid WHERE p.state='repair'
                  AND NOT EXISTS(SELECT 1 FROM manifest WHERE work_id=w.id))", run).next();
            Query(db, R"(
                WITH RECURSIVE expected(work,n,total) AS (
                    SELECT work_id,0,json_extract(data,'$.pageCount') FROM source_info
                    WHERE json_extract(data,'$.pageCount') BETWEEN 1 AND 10000
                    AND coalesce(json_extract(data,'$.type'),'')<>'ugoira'
                    UNION ALL SELECT work,n+1,total FROM expected WHERE n+1<total)
                INSERT INTO inspection_item(run,kind,item,work,page)
                SELECT ?,'page',work,work,n FROM expected)", run).next();
        }
    }
    tx.commit();
    return run;
}

QString checkFile(Location file, bool deep, int rate, ScanControl &control)
{
    if (directoryIdentity(file.root) != file.identity || file.identity.isEmpty())
    {
        return "目录离线";
    }
    const auto path = file.path();
    const auto stamp = fileStamp(path);
    if (stamp.isEmpty())
    {
        return QFileInfo::exists(path) ? "不可访问" : "文件缺失";
    }
    const bool changed = stamp != file.stamp;
    file.stamp = stamp;
    file.status = "ok";
    if (!file.available())
    {
        return "路径异常";
    }
    if (file.bytes >= 0 && QFileInfo(path).size() != file.bytes)
    {
        return "长度异常";
    }
    if (deep || changed)
    {
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly))
        {
            return "不可访问";
        }
        QCryptographicHash h(QCryptographicHash::Sha256);
        QElapsedTimer clock;
        clock.start();
        // 指定限速时一次只检查一个文件，按已读字节等待，期间仍可暂停。
        while (!input.atEnd() && !control.pause)
        {
            const auto chunk = input.read(256 * 1024);
            if (chunk.isEmpty())
            {
                return "读取失败";
            }
            h.addData(chunk);
            while (rate > 0 && !control.pause && input.pos() * 1000 / (qint64(rate) * 1024) > clock.elapsed())
            {
                QThread::msleep(20);
            }
        }
        if (fileStamp(path) != stamp || QString::fromLatin1(h.result().toHex()) != file.hash)
        {
            return "摘要不符";
        }
    }
    return changed ? "文件已替换" : "ok";
}

QString checkPage(Database &db, qint64 work, int page)
{
    Query last(db, R"(
        SELECT p.state,p.selected,json_extract(p.data,'$.version') FROM work w JOIN task_page p ON p.pid=w.external_id
        WHERE w.id=? AND p.page=? AND p.state<>'archived' ORDER BY p.id DESC LIMIT 1)", work, page);
    const bool known = last.next();
    const bool local = Query(db, R"(SELECT 1 FROM file_ref x JOIN file_location f ON f.id=x.file_id
        WHERE x.work_id=? AND x.page=? AND x.active AND f.status='ok')", work, page).next();
    if (!local)
    {
        return known && !last.number(1) ? "未选页" : "缺页";
    }
    if (known && !last.text(2).isEmpty() && Query(db, R"(
        SELECT 1 FROM original WHERE work_id=? AND page_no=? AND preferred AND version<>?)",
        work, page, last.text(2)).next())
    {
        return "版本差异";
    }
    return "ok";
}

QString check(Database &db, qint64 run, const QString &kind, qint64 id, qint64 work, int page,
    const Inspection &options, ScanControl &control, QString &detail)
{
    if (kind == "page")
    {
        detail = QString("p%1").arg(page);
        return checkPage(db, work, page);
    }
    if (kind == "root")
    {
        Query root(db, "SELECT path,identity FROM library_root WHERE id=?", id);
        if (!root.next() || directoryIdentity(root.text()) != root.text(1))
        {
            detail = root.text();
            return "目录离线";
        }
        detail = root.text();
        root.next();
        if (options.manual)
        {
            return findOrphans(db, id, detail, run, control);
        }
        return "ok";
    }
    if (kind == "media")
    {
        for (const auto &asset : versions(db, work))
        {
            if (asset.id == id)
            {
                detail = asset.file.path();
                const auto result = checkFile(asset.file, options.deep, options.rate, control);
                if (result != "ok" || asset.kind != "ugoira")
                {
                    return result;
                }
                detail = Ugoira::table(asset).path();
                return checkFile(Ugoira::table(asset), options.deep, options.rate, control);
            }
        }
        return "版本已变化";
    }
    if (kind == "json")
    {
        Query row(db, "SELECT r.path,r.identity,m.path,m.hash FROM manifest m JOIN library_root r ON r.id=m.root_id WHERE work_id=?", work);
        if (!row.next())
        {
            return "档案缺失";
        }
        Location file;
        file.root = row.text();
        file.identity = row.text(1);
        file.relative = row.text(2);
        file.hash = row.text(3);
        file.bytes = -1;
        file.stamp = fileStamp(file.path());
        detail = file.path();
        const auto status = checkFile(file, true, options.rate, control);
        if (status == "ok")
        {
            QFile input(file.path());
            if (!input.open(QIODevice::ReadOnly) || input.size() > 64 * 1024 * 1024)
            {
                return "档案不可读";
            }
            const auto data = decode(QString::fromUtf8(input.readAll()));
            const auto pages = data.value("pages").toArray();
            const auto pid = manifestSource(data).value("id").toString();
            if (pid.isEmpty() || !Query(db, "SELECT 1 FROM work WHERE id=? AND external_id=?", work, pid).next()
                || (pages != manifestPages(db, work) && pages != manifestPages(db, work, true)))
            {
                return "档案与索引不符";
            }
        }
        return status == "文件缺失" ? "档案缺失" : status == "摘要不符" ? "档案不符" : status;
    }
    return "引用变化";
}

struct Check
{
    qint64 id;
    QString kind;
    qint64 item;
    qint64 work;
    int page;
    Location file;
    QString status;
    QString detail;
};

QList<Check> nextBatch(Database &db, qint64 run, int limit)
{
    // 分段取得文件快照，读盘前释放游标。页检查必须能看见前面文件检查提交的状态。
    Query rows(db, R"(
        SELECT f.id,r.path,r.identity,f.path,f.stamp,f.status,b.sha256,b.width,b.height,b.bytes,f.page_no,
               i.id,i.kind,i.item,i.work,i.page
        FROM inspection_item i LEFT JOIN file_location f ON i.kind='file' AND f.id=i.item
        LEFT JOIN library_root r ON r.id=f.root_id LEFT JOIN blob_content b ON b.id=f.content_id
        WHERE i.run=? AND i.status='' ORDER BY i.id LIMIT ?)", run, limit);
    QList<Check> batch;
    while (rows.next())
    {
        const auto kind = rows.text(12);
        if (!batch.isEmpty() && kind != batch.constFirst().kind)
        {
            break;
        }
        auto &item = batch.emplaceBack(rows.number(11), kind, rows.number(13), rows.number(14), int(rows.number(15)));
        if (kind == "file")
        {
            item.file = readLocation(rows);
        }
    }
    return batch;
}

void checkBatch(Database &db, qint64 run, QList<Check> &batch, QThreadPool &readers,
                const Inspection &options, ScanControl &control)
{
    if (batch.constFirst().kind == "file")
    {
        const auto verify = [&](Check &item)
        {
            if (control.pause)
            {
                return;
            }
            const auto &file = item.file;
            // 已知损坏的文件即使长度和时间戳未变，也要重新核实内容才能恢复正常状态。
            const auto status = file.id ? checkFile(file, options.deep || file.status != "ok", options.rate, control)
                                        : QString("引用变化");
            if (!control.pause)
            {
                item.status = status;
                item.detail = file.path();
            }
        };
        if (batch.size() == 1)
        {
            verify(batch.first());
        }
        else
        {
            QtConcurrent::blockingMap(&readers, batch, verify);
        }
    }
    else
    {
        for (auto &item : batch)
        {
            if (control.pause)
            {
                break;
            }
            const auto status = check(db, run, item.kind, item.item, item.work, item.page, options, control, item.detail);
            if (!control.pause)
            {
                item.status = status;
            }
        }
    }

    // 暂停时只提交已完成项。文件状态和巡检进度一起落库，未完成的项留给下次继续。
    Transaction tx(db);
    int completed = 0;
    for (const auto &item : std::as_const(batch))
    {
        const auto &status = item.status;
        if (status.isEmpty())
        {
            continue;
        }
        const auto &file = item.file;
        if (file.id && status != "目录离线")
        {
            const QString value = status == "ok" ? "ok" : status == "文件缺失" ? "missing" : "unreadable";
            Query(db, "UPDATE file_location SET status=? WHERE id=? AND stamp=? AND status<>?",
                value, file.id, file.stamp, value).next();
        }
        Query(db, "UPDATE inspection_item SET status=?,detail=? WHERE id=?", status,
            status == "ok" ? QString() : item.detail, item.id).next();
        ++completed;
    }
    tx.commit();
    control.processed += completed;
}
}

qint64 inspectLibrary(const QString &path, const Inspection &request, ScanControl &control)
{
    Database db(path);
    db.enableStatementCache();
    const auto run = prepare(db, request);
    try
    {
        auto options = request;
        Query params(db, "SELECT deep,manual,rate FROM inspection WHERE id=?", run);
        params.next();
        options.deep = params.number();
        options.manual = params.number(1);
        options.rate = int(params.number(2));
        params.next();
        Query integrity(db, "PRAGMA quick_check");
        if (!integrity.next() || integrity.text() != "ok" || Query(db, "PRAGMA foreign_key_check").next())
        {
            throw std::runtime_error("数据库完整性或外键校验失败。");
        }
        integrity.next();
        QThreadPool readers;
        readers.setMaxThreadCount(localReadThreads());
        while (!control.pause)
        {
            auto batch = nextBatch(db, run, options.rate > 0 ? 1 : 64);
            if (batch.isEmpty())
            {
                break;
            }
            checkBatch(db, run, batch, readers, options, control);
        }
        Query(db, "UPDATE inspection SET state=? WHERE id=?", QString(control.pause ? "paused" : "done"), run).next();
        return run;
    }
    catch (...)
    {
        Query(db, "UPDATE inspection SET state='paused' WHERE id=?", run).next();
        throw;
    }
}

QJsonArray findings(Database &db, qint64 run)
{
    Query rows(db, R"(SELECT i.id,i.kind,i.work,i.page,w.external_id,i.status,i.detail FROM inspection_item i
        LEFT JOIN work w ON w.id=i.work WHERE i.run=? AND i.status NOT IN ('ok','') ORDER BY i.id)", run);
    QJsonArray items;
    while (rows.next())
    {
        QJsonObject entry;
        const QStringList fields =
        {
            "id", "kind", "work", "page", "pid", "status", "detail"
        };
        for (int i = 0; i < fields.size(); ++i)
        {
            entry.insert(fields.at(i), i == 0 || i == 2 || i == 3 ? QJsonValue(rows.number(i)) : QJsonValue(rows.text(i)));
        }
        items.append(entry);
    }
    return items;
}

void repairManifest(Database &db, qint64 work)
{
    Transaction tx(db);
    Query row(db, R"(
        SELECT t.root_id,p.target,d.detail FROM task_page p JOIN discovery d USING(run,pid)
        JOIN task_run t ON t.id=p.run JOIN work w ON w.external_id=p.pid
        WHERE w.id=? AND p.state='repair' ORDER BY p.id DESC LIMIT 1)", work);
    if (row.next())
    {
        Root root;
        root.id = row.number();
        writeManifest(db, root, work, row.text(1), decode(row.text(2)));
        Query(db, R"(UPDATE task_page SET state='stored',message='' WHERE state='repair'
            AND pid=(SELECT external_id FROM work WHERE id=?))", work).next();
    }
    else
    {
        updateManifest(db, work);
    }
    tx.commit();
}
