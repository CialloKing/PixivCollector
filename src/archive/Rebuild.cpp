#include "Backup.h"
#include "image/Convert.h"
#include "library/Animation.h"
#include "library/Content.h"
#include "library/Recognition.h"
#include "library/Scan.h"

#include <QDirListing>
#include <QImageReader>
#include <QJsonDocument>
#include <QTemporaryDir>

namespace
{
bool recoverPage(Database &db, qint64 work, const QString &pid, int page, const QJsonObject &version)
{
    if (version.value("role") != "original" || version.value("origin") != "pixiv" || page < 0)
    {
        return false;
    }
    const auto hash = version.value("sha256").toString();
    // 旧 rootId 不一定与重建时的编号相同。只在已经扫描的文件中做唯一匹配。
    Query file(db, R"(SELECT f.id,f.content_id,w.site FROM file_location f JOIN blob_content b ON b.id=f.content_id
        JOIN work w ON w.id=f.work_id WHERE f.path_key=? AND b.sha256=? AND b.bytes=? AND f.status='ok')",
        version.value("relativePath").toString().toCaseFolded(), hash, version.value("bytes").toInteger(-1));
    if (!file.next())
    {
        return false;
    }
    const auto id = file.number();
    const auto content = file.number(1);
    const bool local = file.text(2) == "local";
    if (file.next())
    {
        return false;
    }
    assignWork(db, pid, page);
    if (local)
    {
        Query(db, "UPDATE file_location SET work_id=?,page_no=?,manual=1 WHERE id=?", work, page, id).next();
        Query(db, "DELETE FROM hash_candidate WHERE file_id=?", id).next();
    }
    Query(db, "INSERT OR IGNORE INTO file_ref(file_id,work_id,page) VALUES(?,?,?)", id, work, page).next();
    pinLocation(db, id);
    const auto key = version.value("version").toString("sha256:" + hash);
    Query(db, "INSERT OR IGNORE INTO original VALUES(?,?,?,?,?,?)",
        work, page, key, id, content, version.value("current").toBool()).next();
    return sqlite3_changes(db.handle()) == 1;
}

qint64 recoverAsset(Database &db, qint64 work, const QList<Root> &roots, const QJsonObject &entry, qint64 parent = 0)
{
    Media media;
    media.work = work;
    media.kind = entry.value("role").toString();
    media.preferred = entry.value("preferred").toBool();
    auto &file = media.file;
    file.page = entry.value("page").toInt(-1);
    file.relative = entry.value("relativePath").toString();
    file.status = "ok";
    file.bytes = entry.value("bytes").toInteger(-1);
    file.hash = entry.value("sha256").toString();
    // 任务下载的动图按命名模板放在作品目录，只有手动导入的原包固定在内部目录。
    const bool package = media.kind == "ugoira" && file.relative.endsWith(".zip", Qt::CaseInsensitive)
        && entry.value("timeline") == file.relative + ".frames.json";
    const auto format = entry.value("format").toString();
    const bool converted = media.kind == "export" && parent && entry.contains("rootId")
        && Ugoira::conversionFormats().contains(format) && file.relative.endsWith("." + format);
    const bool backup = media.kind == "backup" && file.relative.startsWith(".pixivcollector/");
    if ((!package && !converted && !backup) || file.page < 0
        || QDir::isAbsolutePath(file.relative) || file.relative.contains('\\') || file.relative.contains(':')
        || file.relative.split('/').contains("..") || QDir::cleanPath(file.relative) != file.relative)
    {
        return 0;
    }
    for (const auto &root : roots)
    {
        auto candidate = file;
        candidate.root = root.path;
        candidate.identity = root.identity;
        candidate.stamp = fileStamp(candidate.path());
        if (verified(candidate))
        {
            if (media.root)
            {
                return 0;
            }
            media.root = root.id;
            file = candidate;
        }
    }
    if (!media.root)
    {
        return 0;
    }
    const QStringList fields =
    {
        "timelineHash", "timelineBytes", "frames", "duration", "cover", "coverBytes", "site", "post", "evidence",
        "source", "format", "lossless"
    };
    for (const auto &field : fields)
    {
        media.details.insert(field, entry.value(field));
    }
    if (media.kind == "ugoira")
    {
        media.details.insert("timelineStamp", fileStamp(Ugoira::table(media).path()));
        media.details.insert("coverStamp", fileStamp(Ugoira::cover(media).path()));
        try
        {
            file.size = Ugoira::load(media).size;
        }
        catch (const std::exception &)
        {
            return 0;
        }
    }
    else if (converted)
    {
        media.parent = parent;
        media.preferred = false;
        file.size = QSize(entry.value("width").toInt(), entry.value("height").toInt());
        if (file.size.isEmpty())
        {
            return 0;
        }
    }
    else
    {
        file.size = QImageReader(file.path()).read().size();
        if (file.size.isEmpty())
        {
            return 0;
        }
    }
    return recordMedia(db, media, media.root);
}

int recoverManifest(Database &db, const QList<Root> &roots, const Root &root, const QString &path, bool animation = false)
{
    QFile input(path);
    const auto name = QFileInfo(path).completeBaseName();
    const auto expected = name.endsWith("-meta") ? name.chopped(5) : name;
    if ((!animation && !validPid(expected)) || fileStamp(path).isEmpty()
        || !input.open(QIODevice::ReadOnly) || input.size() > 64 * 1024 * 1024)
    {
        return 0;
    }
    const auto bytes = input.readAll();
    const auto data = QJsonDocument::fromJson(bytes).object();
    const auto info = manifestSource(data);
    const auto pid = info.value("id").toString();
    const auto assets = data.value("media").toArray();
    if (animation)
    {
        // 下载模板可以把画师和标题放进文件名，按清单中的相对路径绑定同名 ZIP。
        const auto zip = QDir(root.path).relativeFilePath(path.chopped(10) + ".zip");
        if (!validPid(pid) || info.value("type") != "ugoira"
            || std::none_of(assets.cbegin(), assets.cend(), [&](const QJsonValue &item)
            {
                const auto asset = item.toObject();
                return asset.value("role") == "ugoira" && asset.value("relativePath") == zip;
            }))
        {
            return 0;
        }
    }
    else if (pid != expected)
    {
        return 0;
    }
    Transaction tx(db);
    const auto work = assignWork(db, pid, -1);
    if (Query(db, "SELECT 1 FROM manifest WHERE work_id=?", work).next())
    {
        return 1;
    }
    int conflicts = 0;
    for (const auto &item : data.value("pages").toArray())
    {
        const auto page = item.toObject();
        const int index = page.value("index").toInt(-1);
        for (const auto &version : page.value("versions").toArray())
        {
            conflicts += !recoverPage(db, work, pid, index, version.toObject());
        }
    }
    QHash<qint64, qint64> packages;
    for (const auto &item : assets)
    {
        const auto asset = item.toObject();
        if (asset.value("role") != "export")
        {
            const auto id = recoverAsset(db, work, roots, asset);
            conflicts += !id;
            if (id && asset.value("role") == "ugoira" && asset.value("id").toInteger() > 0)
            {
                packages.insert(asset.value("id").toInteger(), id);
            }
        }
    }
    for (const auto &item : assets)
    {
        const auto asset = item.toObject();
        if (asset.value("role") == "export")
        {
            conflicts += !recoverAsset(db, work, roots, asset, packages.value(asset.value("parent").toInteger()));
        }
    }
    saveSource(db, work, pid, info);
    Query(db, "UPDATE work SET artist_id=? WHERE id=?", info.value("artistId").toString(), work).next();
    Query(db, "INSERT INTO manifest VALUES(?,?,?,?)", work, root.id,
        QDir(root.path).relativeFilePath(path), Ugoira::hash(bytes)).next();
    tx.commit();
    return conflicts;
}
}

QString rebuildLibrary(const QString &target, const QStringList &paths, ScanControl &control)
{
    if (paths.isEmpty() || QFileInfo::exists(target))
    {
        throw std::invalid_argument("请指定新库和至少一个图片目录。");
    }
    QTemporaryDir stage(QFileInfo(target).absolutePath() + "/.rebuild-XXXXXX");
    if (!stage.isValid())
    {
        throw std::runtime_error("无法创建重建目录。");
    }
    Library library(stage.filePath("library.db"));
    int conflicts = 0;
    for (const auto &path : paths)
    {
        library.addRoot(path);
    }
    const auto roots = library.roots();
    auto &db = library.database();
    QHash<qint64, QStringList> pendingManifests;
    for (const auto &root : roots)
    {
        using Flag = QDirListing::IteratorFlag;
        for (const auto &entry : QDirListing(root.path, QStringList() << "*.json",
            Flag::FilesOnly | Flag::Recursive | Flag::IncludeHidden))
        {
            if (control.pause)
            {
                break;
            }
            const auto path = entry.filePath();
            if (path.endsWith("-meta.json") && QFileInfo::exists(path.chopped(10) + ".zip.frames.json"))
            {
                // 先登记并校验下载生成的 GIF / WebP，避免把它们扫描为另一件原图。
                conflicts += recoverManifest(db, roots, root, path, true);
            }
            else
            {
                const auto name = entry.completeBaseName();
                if (validPid(name.endsWith("-meta") ? name.chopped(5) : name))
                {
                    pendingManifests[root.id] << path;
                }
            }
        }
    }
    for (const auto &root : roots)
    {
        if (!control.pause)
        {
            conflicts += scanRoot(library.databasePath(), root.id, true, control).failures;
        }
    }
    for (const auto &root : roots)
    {
        for (const auto &path : pendingManifests.value(root.id))
        {
            if (control.pause)
            {
                break;
            }
            conflicts += recoverManifest(db, roots, root, path);
        }
    }
    if (control.pause)
    {
        throw std::runtime_error("已取消重建。");
    }
    const auto pending = library.gallery(true).cards.size();
    return saveSnapshot(db, target)
        + QString("\n待识别 %1 件 · 未匹配、未核实或派生文件 %2 项。请巡检并核实根目录。"
            "\n分类、评分、个人标签、订阅和规则需另行导入。账号状态、任务及浏览历史未恢复。").arg(pending).arg(conflicts);
}
