#include "Backup.h"

#include <QDir>
#include <QSet>
#include <QTemporaryDir>
#include <QUuid>

namespace
{
QString identifier(Database &db)
{
    Query id(db, "SELECT uuid FROM library");
    if (!id.next() || QUuid(id.text()).isNull() || QUuid(id.text()).toString(QUuid::WithoutBraces) != id.text())
    {
        throw std::runtime_error("图库标识无效。");
    }
    return id.text();
}

QString snapshot(Database &db, const QString &target, bool restoring)
{
    const QFileInfo file(target);
    if (file.exists() || file.isSymLink() || directoryIdentity(file.absolutePath()).isEmpty()
        || QFileInfo::exists(target + "-wal") || QFileInfo::exists(target + "-shm") || QFileInfo::exists(target + "-journal"))
    {
        throw std::runtime_error("请在在线目录选择一个全新的文件名。");
    }
    QTemporaryDir stage(file.absolutePath() + "/.snapshot-XXXXXX");
    if (!stage.isValid())
    {
        throw std::runtime_error("无法写入快照目录。");
    }
    const auto path = stage.filePath("library.db");
    db.copyTo(path);
    QString report;
    {
        Database copy(path);
        if (restoring)
        {
            // 仅在副本上解除本机浏览器目录绑定，避免切库后自动联网。
            copy.initialize();
            copy.script(R"(
                UPDATE account SET profile=lower(hex(randomblob(16))),verified_at=0;
                UPDATE task_plan SET paused=1;
                UPDATE task_run SET paused=1 WHERE phase NOT IN ('done','cancelled');
                INSERT OR REPLACE INTO download_setting VALUES('pauseAll','1');
                DELETE FROM command_log;
            )");
            Query(copy, "UPDATE library SET uuid=?", QUuid::createUuid().toString(QUuid::WithoutBraces)).next();
        }
        copy.script("UPDATE library SET clean_exit=1; PRAGMA journal_mode=DELETE;");
        report = validateLibrary(copy);
    }
    // 单文件关库后再读一次，确认没有依赖即将清理的 WAL。
    {
        Database check(path, false, true);
        if (report != validateLibrary(check))
        {
            throw std::runtime_error("快照复核失败。");
        }
    }
    if (!QFile::rename(path, target))
    {
        throw std::runtime_error("无法提交快照，请检查剩余空间。");
    }
    return report;
}

void rotate(const QDir &dir, const QString &prefix, const QString &id)
{
    QSet<QDate> weeks;
    QSet<QDate> months;
    int days = 0;
    QStringList expired;
    const auto entries = dir.entryList(QStringList() << prefix + "????-??-??.db",
        QDir::Files | QDir::NoSymLinks, QDir::Name | QDir::Reversed);
    for (const auto &file : entries)
    {
        const auto date = QDate::fromString(file.mid(prefix.size(), 10), Qt::ISODate);
        if (!date.isValid() || file != prefix + date.toString(Qt::ISODate) + ".db")
        {
            continue;
        }
        const auto path = dir.filePath(file);
        try
        {
            Database old(canonicalDatabase(path), false, true);
            if (identifier(old) != id)
            {
                continue;
            }
        }
        catch (const Database::FormatError &)
        {
            // 其他格式的文件不参与保留计数，也不能由当前版本清理。
            continue;
        }
        const auto week = date.addDays(1 - date.dayOfWeek());
        const auto month = date.addDays(1 - date.day());
        const bool keep = ++days <= 7 || (weeks.size() < 4 && !weeks.contains(week))
            || (months.size() < 12 && !months.contains(month));
        weeks.insert(week);
        months.insert(month);
        if (!keep)
        {
            expired.append(path);
        }
    }
    for (const auto &path : expired)
    {
        QFile::remove(path);
    }
}
}

QString validateLibrary(Database &db)
{
    identifier(db);
    Query check(db, "PRAGMA integrity_check");
    if (!check.next() || check.text() != "ok" || Query(db, "PRAGMA foreign_key_check").next()
        || Query(db, R"(SELECT 1 FROM file_ref f WHERE page>=0 AND NOT EXISTS(
            SELECT 1 FROM page WHERE work_id=f.work_id AND page_no=f.page))").next())
    {
        throw std::runtime_error("数据库完整性、外键或页引用校验失败。");
    }
    Query counts(db, R"(SELECT (SELECT count(*) FROM work),(SELECT count(*) FROM page),
        (SELECT count(*) FROM original),(SELECT count(*) FROM file_ref WHERE active),
        (SELECT count(*) FROM (SELECT file_id FROM file_ref WHERE active GROUP BY file_id HAVING count(*)>1)),
        (SELECT count(*) FROM media))");
    counts.next();
    return QString("作品 %1 · 页 %2 · 原图版本 %3 · 有效引用 %4 · 共享文件 %5 · 媒体 %6")
        .arg(counts.number()).arg(counts.number(1)).arg(counts.number(2))
        .arg(counts.number(3)).arg(counts.number(4)).arg(counts.number(5));
}

QString backupFolder(const Library &library)
{
    const auto path = QFileInfo(library.databasePath()).absoluteDir().filePath("backups");
    return library.settings() ? library.settings()->path("library", "backups", path) : path;
}

QString dailyBackup(Library &library, QDate date)
{
    const auto *settings = library.settings();
    const bool create = !settings || settings->values().value("library").toObject().value("backups").toString().trimmed().isEmpty();
    return dailyBackup(library.database(), backupFolder(library), create, date);
}

QString dailyBackup(Database &db, const QString &folder, bool create, QDate date)
{
    QDir dir(folder);
    if (create)
    {
        dir.mkpath(".");
    }
    if (directoryIdentity(dir.absolutePath()).isEmpty())
    {
        throw std::runtime_error("备份目录离线或不存在。");
    }
    const auto id = identifier(db);
    const auto prefix = "PixivCollector-" + id + "-";
    const auto target = dir.filePath(prefix + date.toString(Qt::ISODate) + ".db");
    if (!QFileInfo::exists(target))
    {
        saveSnapshot(db, target);
        rotate(dir, prefix, id);
    }
    else
    {
        Database existing(canonicalDatabase(target), false, true);
        if (identifier(existing) != id)
        {
            throw std::runtime_error("同名备份与当前图库不符。");
        }
    }
    return target;
}

QString saveSnapshot(Database &db, const QString &target)
{
    return snapshot(db, target, false);
}

QString restoreSnapshot(const QString &source, const QString &target)
{
    Database backup(canonicalDatabase(source), false, true);
    identifier(backup);
    return snapshot(backup, target, true);
}
