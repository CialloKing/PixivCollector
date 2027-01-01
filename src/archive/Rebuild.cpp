#include "Backup.h"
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

bool recoverAsset(Database &db, qint64 work, const QList<Root> &roots, const QJsonObject &entry)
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
    if ((media.kind != "ugoira" && media.kind != "backup") || file.page < 0
        || !file.relative.startsWith(".pixivcollector/") || file.relative.contains("..") || file.relative.contains(':'))
    {
        return false;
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
                return false;
            }
            media.root = root.id;
            file = candidate;
        }
    }
    if (!media.root)
    {
        return false;
    }
    const QStringList fields =
    {
        "timelineHash", "timelineBytes", "frames", "duration", "cover", "coverBytes", "site", "post", "evidence"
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
            return false;
        }
    }
    else
    {
        file.size = QImageReader(file.path()).read().size();
        if (file.size.isEmpty())
        {
            return false;
        }
    }
    recordMedia(db, media, media.root);
    return true;
}

int recoverManifest(Database &db, const QList<Root> &roots, const Root &root, const QString &path)
{
    QFile input(path);
    if (!validPid(QFileInfo(path).baseName()) || fileStamp(path).isEmpty()
        || !input.open(QIODevice::ReadOnly) || input.size() > 64 * 1024 * 1024)
    {
        return 0;
    }
    const auto bytes = input.readAll();
    const auto data = QJsonDocument::fromJson(bytes).object();
    const auto pid = data.value("id").toString();
    if (data.value("schemaVersion") != 1 || data.value("site") != "pixiv" || !validPid(pid)
        || pid + ".json" != QFileInfo(path).fileName())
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
    for (const auto &asset : data.value("media").toArray())
    {
        conflicts += !recoverAsset(db, work, roots, asset.toObject());
    }
    QJsonObject info;
    const QStringList fields =
    {
        "id", "title", "tags", "description", "type", "publishedAt", "ai", "pageCount", "bookmarks"
    };
    for (const auto &field : fields)
    {
        info.insert(field, data.value(field));
    }
    const auto artist = data.value("artist").toObject();
    info.insert("artistId", artist.value("id"));
    info.insert("artistName", artist.value("name"));
    saveSource(db, work, pid, info);
    Query(db, "UPDATE work SET artist_id=? WHERE id=?", artist.value("id").toString(), work).next();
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
        const auto root = library.addRoot(path);
        conflicts += scanRoot(library.databasePath(), root, true, control).failures;
    }
    const auto roots = library.roots();
    auto &db = library.database();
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
            conflicts += recoverManifest(db, roots, root, entry.filePath());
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
