#include "Library.h"
#include "Media.h"
#include "Animation.h"
#include "Recognition.h"
#include "archive/Backup.h"

#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QSet>
#include <QUuid>
#include <QtConcurrentRun>
#include <qt_windows.h>

namespace
{
// 盘符、卷标和路径都可被复用。目录和文件使用同卷稳定的文件编号辨别。
QString identity(const QString &path, bool directory)
{
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    const auto handle = CreateFileW(native.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        return QString();
    }
    BY_HANDLE_FILE_INFORMATION info;
    const bool success = GetFileInformationByHandle(handle, &info);
    CloseHandle(handle);
    if (!success || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        || bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory
        || !(info.nFileIndexHigh || info.nFileIndexLow))
    {
        return QString();
    }
    const QString key = QString("%1:%2:%3").arg(info.dwVolumeSerialNumber)
        .arg(info.nFileIndexHigh).arg(info.nFileIndexLow);
    if (directory)
    {
        return key;
    }
    return key + QString(":%1:%2:%3:%4").arg(info.nFileSizeHigh).arg(info.nFileSizeLow)
        .arg(info.ftLastWriteTime.dwHighDateTime).arg(info.ftLastWriteTime.dwLowDateTime);
}

bool containsPath(QString parent, const QString &path)
{
    if (!parent.endsWith('/'))
    {
        parent += '/';
    }
    return path.startsWith(parent, Qt::CaseInsensitive);
}

bool ancestor(const QString &key, const QString &path)
{
    auto dir = QDir(path);
    while (dir.cdUp())
    {
        if (directoryIdentity(dir.absolutePath()) == key)
        {
            return true;
        }
    }
    return false;
}

}

Location readLocation(const Query &row)
{
    Location file;
    file.id = row.number();
    file.root = row.text(1);
    file.identity = row.text(2);
    file.relative = row.text(3);
    file.stamp = row.text(4);
    file.status = row.text(5);
    file.hash = row.text(6);
    file.size = QSize(int(row.number(7)), int(row.number(8)));
    file.bytes = row.number(9);
    file.page = int(row.number(10));
    return file;
}

namespace
{
QHash<QString, QStringList> aliasGroups(const QMap<QString, TagEntry> &words)
{
    // 合并关系双向生效，原始词条仍按用户录入的方向保存，便于撤回某次合并。
    QHash<QString, QStringList> edges;
    for (auto it = words.cbegin(); it != words.cend(); ++it)
    {
        for (const auto &alias : it->aliases)
        {
            edges[it.key()] << alias;
            edges[alias] << it.key();
        }
    }
    QHash<QString, QStringList> groups;
    for (const auto &tag : words.keys())
    {
        if (groups.contains(tag))
        {
            continue;
        }
        QStringList group;
        QSet<QString> seen;
        group << tag;
        seen.insert(tag);
        for (int i = 0; i < group.size(); ++i)
        {
            for (const auto &alias : edges.value(group.at(i)))
            {
                if (!seen.contains(alias))
                {
                    seen.insert(alias);
                    group << alias;
                }
            }
        }
        for (const auto &name : std::as_const(group))
        {
            groups.insert(name, group);
        }
    }
    return groups;
}
}

QString fileStamp(const QString &path)
{
    return identity(path, false);
}

QString directoryIdentity(const QString &path)
{
    return identity(path, true);
}

QString Location::path() const
{
    return QDir(root).filePath(relative);
}

bool Location::available() const
{
    if (status != "ok" || identity.isEmpty() || stamp.isEmpty() || QDir::isAbsolutePath(relative)
        || relative.contains(':') || relative.contains('\\') || relative.split('/').contains("..")
        || QDir::cleanPath(relative) != relative
        || directoryIdentity(root) != identity || fileStamp(path()) != stamp)
    {
        return false;
    }
    // 扫描结束后子目录也可能换成联接点，打开前再查一次路径。
    auto parent = QFileInfo(path()).absoluteDir();
    while (parent.absolutePath() != root)
    {
        if (directoryIdentity(parent.absolutePath()).isEmpty() || !parent.cdUp())
        {
            return false;
        }
    }
    return true;
}

Library::Library(const QString &path, const Settings *settings, Backup mode)
    : path_(canonicalDatabase(path)), settings_(settings), lock_(path_ + ".lock")
{
    if (!QFileInfo(path_).absoluteDir().mkpath("."))
    {
        throw std::runtime_error("无法创建图库目录。");
    }
    lock_.setStaleLockTime(0);
    if (!lock_.tryLock())
    {
        throw LockError("图库正在使用或锁文件不可写。");
    }
    db_ = std::make_unique<Database>(path_, true);
    db_->initialize();
    if (settings_ && mode == Backup::Wait)
    {
        try
        {
            dailyBackup(*this, QDate::currentDate());
        }
        catch (const std::exception &e)
        {
            backupWarning = "每日快照未完成，旧备份保留。" + QString::fromUtf8(e.what());
        }
    }
    accounts_ = std::make_unique<Accounts>(*db_);
    db_->script(R"(
        CREATE TEMP TABLE offline(root_id INTEGER PRIMARY KEY);
        CREATE TEMP VIEW root_state AS
            SELECT s.root_id,o.root_id IS NOT NULL AS offline,s.state,s.generation
            FROM scan_run s LEFT JOIN offline o USING(root_id);
        CREATE TEMP VIEW changed_root AS
            -- 完整扫描之间仅轮次变化，不影响可读页和封面。暂停或未完成时仍要按轮次检查。
            SELECT s.* FROM root_state s LEFT JOIN gallery_root g USING(root_id)
            WHERE g.root_id IS NULL OR s.offline<>g.offline OR s.state<>g.state
                OR (s.state NOT IN ('ready','new') AND s.generation<>g.generation);
        -- 与图库一致，避免把人工改归属后留下的旧 PID 重新抓回。按主键顺序续跑。
        CREATE TEMP VIEW refresh_work AS
            SELECT id,external_id FROM work w NOT INDEXED WHERE w.site='pixiv' AND (
                EXISTS(SELECT 1 FROM file_ref WHERE work_id=w.id AND active=1)
                OR EXISTS(SELECT 1 FROM media WHERE work_id=w.id)
                OR (EXISTS(SELECT 1 FROM source_info WHERE work_id=w.id)
                    AND EXISTS(SELECT 1 FROM work_origin WHERE work_id=w.id)));
        CREATE TEMP VIEW files AS
            SELECT f.id,r.path AS root,r.identity,f.path,f.stamp,
                CASE WHEN o.root_id IS NOT NULL THEN 'offline'
                     WHEN s.state NOT IN ('ready','new') AND f.seen<>s.generation THEN 'unchecked'
                     ELSE f.status END AS availability,
                b.sha256,b.width,b.height,b.bytes,x.page,x.rowid AS ref,x.work_id,
                CASE WHEN x.work_id=f.work_id THEN f.title ELSE x.title END AS title,
                CASE WHEN x.work_id=f.work_id THEN f.artist ELSE x.artist END AS artist,
                CASE WHEN x.work_id=f.work_id AND x.page=coalesce(f.page_no,-1) THEN f.evidence
                     ELSE '共享文件 · SHA-256 与长度一致' END AS evidence,f.manual,f.metadata,
                EXISTS(SELECT 1 FROM original v WHERE v.work_id=x.work_id AND v.page_no=x.page
                    AND v.file_id=f.id AND v.content_id=f.content_id AND preferred=1) AS preferred
            FROM file_ref x JOIN file_location f ON f.id=x.file_id JOIN library_root r ON f.root_id=r.id
            JOIN scan_run s ON r.id=s.root_id JOIN blob_content b ON f.content_id=b.id
            LEFT JOIN offline o ON f.root_id=o.root_id WHERE x.active=1;
    )");
    if (settings_ && mode == Backup::Background)
    {
        // 每日快照使用独立只读连接，避免阻塞图库首屏。
        const bool create = settings_->values().value("library").toObject().value("backups").toString().trimmed().isEmpty();
        daily = QtConcurrent::run([path = path_, folder = backupFolder(*this), create, date = QDate::currentDate()]()
        {
            try
            {
                Database source(path, false, true);
                dailyBackup(source, folder, create, date);
                return QString();
            }
            catch (const std::exception &e)
            {
                return "每日快照未完成，旧备份保留。" + QString::fromUtf8(e.what());
            }
        });
    }
}

Library::~Library()
{
    // 快速退出时仍持有图库锁，防止另一实例同时轮换快照。
    daily.waitForFinished();
    // 标记失败时保留未正常退出状态，下一次打开会重新校验。
    sqlite3_exec(db_->handle(), "UPDATE library SET clean_exit=1", nullptr, nullptr, nullptr);
}

QString Library::databasePath() const
{
    return path_;
}

QString Library::thumbnailPath() const
{
    const auto fallback = path_ + ".thumbnails";
    const auto cache = settings_ ? settings_->path("cache", "thumbnails", fallback) : fallback;
    if (cache != fallback)
    {
        // 外部配置或换库后再次核对，不能让下一轮扫描把缩略图当成原图。
        Query paths(*db_, "SELECT path FROM library_root");
        while (paths.next())
        {
            if (containsPath(paths.text(), cache) || containsPath(cache, paths.text())
                || !paths.text().compare(cache, Qt::CaseInsensitive))
            {
                qWarning("自定义缩略图目录与图库重叠，已退回默认缓存目录。");
                return fallback;
            }
        }
    }
    return cache;
}

QList<Root> Library::roots()
{
    Query rows(*db_, R"(
        SELECT r.id,r.path,r.identity,r.pattern,r.writable,s.state,s.message
        FROM library_root r JOIN scan_run s ON r.id=s.root_id ORDER BY r.id)");
    QList<Root> result;
    while (rows.next())
    {
        Root root;
        root.id = rows.number();
        root.path = rows.text(1);
        root.identity = rows.text(2);
        root.pattern = rows.text(3);
        root.writable = rows.number(4);
        root.state = rows.text(5);
        root.message = rows.text(6);
        root.online = directoryIdentity(root.path) == root.identity;
        ULARGE_INTEGER available = ULARGE_INTEGER();
        if (root.online && GetDiskFreeSpaceExW(QDir::toNativeSeparators(root.path).toStdWString().c_str(),
                &available, nullptr, nullptr))
        {
            root.freeBytes = qint64(available.QuadPart);
        }
        result.append(root);
    }
    return result;
}

QString Library::validateRoot(const QString &path, qint64 except)
{
    const auto canonical = QFileInfo(path).canonicalFilePath();
    const auto key = directoryIdentity(canonical);
    if (canonical.isEmpty() || key.isEmpty() || directoryIdentity(path) != key)
    {
        throw std::runtime_error("无法核实目录身份，请选择可访问的实际目录。");
    }
    const auto cache = thumbnailPath();
    if (containsPath(canonical, cache) || containsPath(cache, canonical) || !canonical.compare(cache, Qt::CaseInsensitive)
        || containsPath(canonical, path_) || ancestor(key, QFileInfo(path_).absolutePath())
        || directoryIdentity(QFileInfo(path_).absolutePath()) == key)
    {
        throw std::runtime_error("图片目录不能包含当前图库数据库或与缩略图目录重叠。");
    }
    for (const Root &root : roots())
    {
        if (root.id != except && (root.identity == key || !root.path.compare(canonical, Qt::CaseInsensitive)
            || containsPath(canonical, root.path) || containsPath(root.path, canonical)
            || ancestor(root.identity, canonical) || (root.online && ancestor(key, root.path))))
        {
            throw std::runtime_error("此目录与已有目录重复或嵌套。换盘符请使用重新定位。");
        }
    }
    return canonical;
}

qint64 Library::addRoot(const QString &path, const QString &pattern)
{
    compilePattern(pattern);
    const auto canonical = validateRoot(path);
    Transaction tx(*db_);
    Query(*db_, "INSERT INTO library_root(path,identity,pattern) VALUES(?,?,?)",
          canonical, directoryIdentity(canonical), pattern).next();
    const auto id = sqlite3_last_insert_rowid(db_->handle());
    Query(*db_, "INSERT INTO scan_run(root_id,generation,state) VALUES(?,0,'new')", id).next();
    tx.commit();
    return id;
}

void Library::relocate(qint64 root, const QString &path)
{
    const auto canonical = validateRoot(path, root);
    Query(*db_, "UPDATE library_root SET path=? WHERE id=? AND identity=?",
        canonical, root, directoryIdentity(canonical)).next();
    if (!sqlite3_changes(db_->handle()))
    {
        throw std::runtime_error("卷或目录身份不符，已保留原关联。");
    }
}

void Library::setDefault(qint64 root)
{
    for (const auto &item : roots())
    {
        if (item.id == root && item.online && QFileInfo(item.path).isWritable())
        {
            Transaction tx(*db_);
            db_->script("UPDATE library_root SET writable=0 WHERE writable=1");
            Query(*db_, "UPDATE library_root SET writable=1 WHERE id=?", root).next();
            tx.commit();
            return;
        }
    }
    throw std::runtime_error("该目录离线或不可写，无法设为默认归档位置。");
}

qint64 assignWork(Database &db, const QString &pid, int page, qint64 localId)
{
    if (pid.isEmpty() && localId)
    {
        return localId;
    }
    const QString site = pid.isEmpty() ? "local" : "pixiv";
    const auto key = pid.isEmpty() ? QUuid::createUuid().toString(QUuid::Id128) : pid;
    Query(db, "INSERT OR IGNORE INTO work(site,external_id,added_at) VALUES(?,?,?)",
        site, key, QDateTime::currentMSecsSinceEpoch()).next();
    Query row(db, "SELECT id FROM work WHERE site=? AND external_id=?", site, key);
    row.next();
    const auto work = row.number();
    if (page >= 0)
    {
        Query(db, "INSERT OR IGNORE INTO page VALUES(?,?)", work, page).next();
    }
    return work;
}

qint64 Library::confirm(qint64 file, const QString &pid, int page)
{
    if (!validPid(pid) || page < -1)
    {
        throw std::runtime_error("请填写有效的 PID。页号可留空。");
    }
    Transaction tx(*db_);
    if (Query(*db_, "SELECT 1 FROM file_ref WHERE file_id=? AND (active=0 OR "
        "(SELECT count(*) FROM file_ref WHERE file_id=?)>1)", file, file).next())
    {
        throw std::runtime_error("共享或已移出的文件不能直接改归属，请先核对关联。");
    }
    const auto work = assignWork(*db_, pid, page);
    carryLocalMarks(*db_, file, work);
    Query(*db_, "UPDATE file_location SET work_id=?,page_no=nullif(?,-1),manual=1 WHERE id=?",
        work, page, file).next();
    if (!sqlite3_changes(db_->handle()))
    {
        throw std::runtime_error("找不到此文件记录。");
    }
    Query(*db_, "DELETE FROM hash_candidate WHERE file_id=?", file).next();
    tx.commit();
    return work;
}

void Gallery::recount()
{
    files = bytes = 0;
    QSet<QString> counted;
    for (const auto &card : std::as_const(cards))
    {
        files += card.files;
        bytes += card.bytes;
        for (auto it = shared.constFind(card.id); it != shared.cend() && it.key() == card.id; ++it)
        {
            if (counted.contains(it->first))
            {
                --files;
                bytes -= it->second;
            }
            counted.insert(it->first);
        }
    }
}

namespace
{
void refreshShared(Database &db, bool initialized)
{
    if (initialized && !Query(db, "SELECT 1 FROM gallery_dirty").next())
    {
        return;
    }
    // 日常归档只检查新涉及的文件身份和原有共享项。限制临时候选量，大批导入直接顺序聚合。
    if (initialized && !Query(db, R"(
        SELECT 1 FROM gallery_dirty d CROSS JOIN file_ref x ON x.work_id=d.work_id AND x.active=1
        LIMIT 1 OFFSET 4096)").next())
    {
        db.script(R"(
            INSERT OR IGNORE INTO gallery_shared
                SELECT f.stamp FROM gallery_dirty d
                CROSS JOIN file_ref x ON x.work_id=d.work_id AND x.active=1
                CROSS JOIN file_location f ON f.id=x.file_id;
            DELETE FROM gallery_shared WHERE NOT EXISTS (
                SELECT 1 FROM file_location f CROSS JOIN file_ref x ON x.file_id=f.id AND x.active=1
                WHERE f.stamp=gallery_shared.stamp LIMIT 1 OFFSET 1);
        )");
        return;
    }
    db.script(R"(
        CREATE TABLE IF NOT EXISTS gallery_shared(stamp TEXT PRIMARY KEY) WITHOUT ROWID;
        DELETE FROM gallery_shared;
        INSERT OR IGNORE INTO gallery_shared
            SELECT stamp FROM file_location GROUP BY stamp HAVING count(*)>1
            UNION ALL SELECT f.stamp FROM file_location f WHERE f.id IN (
                SELECT file_id FROM file_ref WHERE active=1 GROUP BY file_id HAVING count(*)>1);
    )");
}

void refreshGroups(Database &db)
{
    // 旧图库可能已有完整的作品汇总，但尚未缓存硬链接和多重引用。
    const bool hasShared = Query(db, "SELECT 1 FROM sqlite_schema WHERE type='table' AND name='gallery_shared'").next();
    // 离线或暂停扫描会改变可读页和封面优先级，即使文件记录本身没有变化。
    if (hasShared && !Query(db, "SELECT 1 FROM gallery_dirty UNION ALL SELECT 1 FROM changed_root").next())
    {
        return;
    }
    Transaction transaction(db);
    // 单纯切换离线状态不改变共享关系。
    refreshShared(db, hasShared);
    db.script(R"(
        INSERT OR IGNORE INTO gallery_dirty
        SELECT x.work_id FROM changed_root r
        CROSS JOIN file_location f ON f.root_id=r.root_id
        CROSS JOIN file_ref x ON x.file_id=f.id AND x.active=1;
        DELETE FROM gallery_root;
        INSERT INTO gallery_root SELECT * FROM root_state;
    )");
    if (Query(db, "SELECT 1 FROM gallery_dirty").next())
    {
        // 使用稳定的文件和页编号，VACUUM 后也不依赖 file_ref 的隐式 rowid。
        db.script(R"(
            DELETE FROM gallery_group WHERE work_id IN (SELECT work_id FROM gallery_dirty);
            INSERT INTO gallery_group
            WITH summary AS (
                SELECT work_id,count(*),count(DISTINCT nullif(page,-1)),max(page=-1),sum(bytes),max(page),
                    count(DISTINCT CASE WHEN availability NOT IN ('missing','unreadable') THEN nullif(page,-1) END),
                    max(title),max(artist)
                FROM files WHERE work_id IN (SELECT work_id FROM gallery_dirty) GROUP BY work_id)
            SELECT g.*,x.file_id,x.page FROM summary g JOIN file_ref x ON x.rowid=(
                SELECT ref FROM files WHERE work_id=g.work_id
                ORDER BY availability!='ok',page=-1,page,preferred DESC,id LIMIT 1);
            DELETE FROM gallery_dirty;
        )");
    }
    transaction.commit();
}
}

Gallery Library::gallery(bool pendingOnly)
{
    db_->script("DELETE FROM offline");
    for (const Root &root : roots())
    {
        if (!root.online)
        {
            Query(*db_, "INSERT INTO offline VALUES(?)", root.id).next();
        }
    }
    refreshGroups(*db_);
    const auto words = dictionary();
    const auto groups = aliasGroups(words);
    // 先聚合来源，避免同一作品被多个账号取得时放大文件数或产生重复卡片。
    QHash<qint64, QList<Origin>> origins;
    Query sources(*db_, R"(
        SELECT o.work_id,o.uid,a.name,o.kind,o.last_seen,coalesce(aw.bookmarked,-1),coalesce(aa.following,-1),
               b.visibility
        FROM work_origin o JOIN account a USING(uid) JOIN account_work aw USING(uid,work_id)
        LEFT JOIN bookmark_item b USING(uid,work_id)
        JOIN work w ON w.id=o.work_id
        LEFT JOIN account_artist aa ON aa.uid=o.uid AND aa.artist=w.artist_id
        ORDER BY o.work_id,o.uid,o.kind)");
    while (sources.next())
    {
        Origin origin;
        origin.uid = sources.text(1);
        origin.name = sources.text(2);
        origin.entry = sources.text(3);
        origin.lastSeen = sources.number(4);
        origin.visibility = sources.text(7);
        if (sources.number(5) >= 0)
        {
            origin.bookmarked = sources.number(5) != 0;
        }
        if (sources.number(6) >= 0)
        {
            origin.following = sources.number(6) != 0;
        }
        origins[sources.number()].append(origin);
    }
    QHash<qint64, QList<Media>> assets;
    for (const auto &media : versions(*db_))
    {
        assets[media.work].append(media);
    }
    Query rows(*db_, R"(
        SELECT f.id,r.path,r.identity,f.path,f.stamp,
               CASE WHEN o.root_id IS NOT NULL THEN 'offline'
                    WHEN scan.state NOT IN ('ready','new') AND f.seen<>scan.generation THEN 'unchecked'
                    ELSE f.status END,b.sha256,b.width,b.height,b.bytes,g.page,
               w.id,CASE WHEN w.site='pixiv' THEN w.external_id END,g.title,g.artist,
               g.pages,g.count_files,g.pending,g.total,w.added_at,g.highest,g.present,l.data,l.revision,s.data,
               nullif(s.past_tags,'[]')
        FROM work w LEFT JOIN gallery_group g ON w.id=g.work_id
        LEFT JOIN local_work l ON w.id=l.work_id LEFT JOIN source_info s ON w.id=s.work_id
        LEFT JOIN file_location f ON f.id=g.cover LEFT JOIN library_root r ON r.id=f.root_id
        LEFT JOIN scan_run scan ON scan.root_id=r.id LEFT JOIN offline o ON o.root_id=r.id
        LEFT JOIN blob_content b ON b.id=f.content_id
        WHERE (?=0 OR g.pending) AND (g.work_id IS NOT NULL OR (s.work_id IS NOT NULL
            AND EXISTS(SELECT 1 FROM work_origin origin WHERE origin.work_id=w.id))
            OR EXISTS(SELECT 1 FROM media WHERE work_id=w.id))
        ORDER BY w.added_at DESC,w.id DESC)", pendingOnly);
    Gallery result;
    if (!pendingOnly)
    {
        // 已有汇总的作品占大多数，预留空间以免多次搬移带有完整资料的卡片。
        Query count(*db_, "SELECT count(*) FROM gallery_group");
        count.next();
        result.cards.reserve(count.number());
    }
    while (rows.next())
    {
        auto &card = result.cards.emplaceBack();
        card.cover = readLocation(rows);
        card.id = rows.number(11);
        card.origins = origins.take(card.id);
        card.pid = rows.text(12);
        card.title = rows.text(13);
        card.artist = rows.text(14);
        card.pages = int(rows.number(15));
        card.files = int(rows.number(16));
        card.pending = rows.number(17);
        card.bytes = rows.number(18);
        card.added = rows.number(19);
        card.highest = card.files ? int(rows.number(20)) : -1;
        if (!card.files)
        {
            card.cover.status = "metadata";
            card.cover.size = QSize(1, 1);
        }
        card.present = int(rows.number(21));
        card.marks = Marks::decode(rows.text(22), rows.number(23));
        card.source = rows.json(24).object();
        if (card.source.value("type") == "ugoira")
        {
            // 单张预览图不能代替原帧和时间表。
            card.present = 0;
        }
        for (const auto &asset : assets.take(card.id))
        {
            card.versions << asset.label();
            if (asset.kind != "export")
            {
                ++card.files;
                card.bytes += asset.file.bytes;
            }
            if (asset.kind == "ugoira" && asset.preferred)
            {
                card.animated = true;
                card.cover = Ugoira::cover(asset);
                card.present = asset.file.available() && Ugoira::table(asset).available() ? 1 : 0;
                card.pages = card.present;
                card.highest = 0;
            }
            if (asset.kind == "ugoira")
            {
                card.bytes += Ugoira::table(asset).bytes;
                ++card.files;
            }
            if (!card.animated && asset.kind == "backup" && asset.file.available()
                && (card.cover.status != "ok" || (asset.preferred && card.cover.page == asset.file.page)
                    || card.cover.page > asset.file.page))
            {
                card.cover = asset.file;
            }
        }
        if (card.title.isEmpty() || !card.origins.isEmpty())
        {
            card.title = card.source.value("title").toString(card.title);
        }
        if (card.artist.isEmpty() || !card.origins.isEmpty())
        {
            card.artist = card.source.value("artistName").toString(card.artist);
        }
        card.tags = card.source.value("tags").toVariant().toStringList();
        for (const auto &tag : card.source.value("tagsTranslOnly").toArray())
        {
            const auto word = tag.toString();
            if (!word.isEmpty() && !card.tags.contains(word) && !card.translations.contains(word))
            {
                card.translations << word;
            }
        }
        card.pastTags = rows.json(25).toVariant().toStringList();
        for (const auto &tag : std::as_const(card.tags))
        {
            for (const auto &name : groups.value(tag))
            {
                const auto translation = words.value(name).translation;
                if (!translation.isEmpty() && !card.translations.contains(translation))
                {
                    card.translations << translation;
                }
                if (!card.tags.contains(name) && !card.aliases.contains(name))
                {
                    card.aliases << name;
                }
            }
        }
    }
    // 只携带重复的文件身份。筛选后仍能计算实际文件数，独立副本按各自占用计入。
    Query shared(*db_, R"(
        SELECT x.work_id,f.stamp,b.bytes FROM gallery_shared s
        CROSS JOIN file_location f ON f.stamp=s.stamp
        CROSS JOIN file_ref x ON x.file_id=f.id AND x.active=1
        JOIN blob_content b ON b.id=f.content_id)");
    while (shared.next())
    {
        result.shared.insert(shared.number(), qMakePair(shared.text(1), shared.number(2)));
    }
    result.recount();
    return result;
}

QList<Location> Library::locations(qint64 work)
{
    Query rows(*db_, R"(
        SELECT id,root,identity,path,stamp,availability,sha256,width,height,bytes,page,evidence,manual,metadata
        FROM files WHERE work_id=? ORDER BY page=-1,page,preferred DESC,id)", work);
    QList<Location> result;
    while (rows.next())
    {
        auto file = readLocation(rows);
        file.evidence = (rows.number(12) ? "人工确认\n" : QString()) + rows.text(11);
        file.metadata = rows.text(13);
        result.append(file);
    }
    return result;
}
