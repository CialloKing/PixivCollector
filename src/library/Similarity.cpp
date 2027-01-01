#include "Similarity.h"
#include "ReadPool.h"
#include "image/Tile.h"

#include <QDateTime>
#include <QSet>
#include <QtConcurrentMap>
#include <array>
#include <bit>

namespace
{
struct Entry
{
    qint64 id;
    qint64 hash;
};

struct Pending
{
    qsizetype index;
    QList<Location> files;
    std::optional<qint64> hash;
};

QList<Location> activeFiles(Database &db, qint64 content)
{
    // 只取解码需要的路径和校验信息，不展开同一文件的每一条作品引用、来源和历史版本。
    Query rows(db, R"(
        SELECT f.id,r.path,r.identity,f.path,f.stamp,f.status,b.sha256,b.width,b.height,b.bytes,-1
        FROM file_location f JOIN library_root r ON r.id=f.root_id JOIN blob_content b ON b.id=f.content_id
        WHERE f.content_id=? AND f.status='ok'
          AND EXISTS(SELECT 1 FROM file_ref x WHERE x.file_id=f.id AND x.active=1) ORDER BY f.id)", content);
    QList<Location> files;
    while (rows.next())
    {
        files.append(readLocation(rows));
    }
    return files;
}

void calculate(Pending &item, ScanControl &control)
{
    for (const auto &file : std::as_const(item.files))
    {
        if (control.pause)
        {
            return;
        }
        if (verified(file))
        {
            const auto image = decodeTile(file, QRect(QPoint(), file.size), QSize(32, 32));
            if (!image.isNull())
            {
                item.hash = Perceptual::hash(image);
                break;
            }
        }
    }
    ++control.processed;
}

QList<Entry> indexImages(Database &db, ScanControl &control, int &unavailable)
{
    QThreadPool readers;
    readers.setMaxThreadCount(localReadThreads());
    QList<Entry> entries;
    qint64 cursor = 0;
    while (!control.pause)
    {
        QList<Entry> batch;
        {
            // 分段释放读快照，避免解码时阻塞写入或长期保留 WAL。
            Query rows(db, R"(
                SELECT b.id,coalesce(p.hash,-1) FROM blob_content b
                LEFT JOIN fingerprint p ON p.content_id=b.id AND p.algorithm=?
                WHERE b.id>? AND EXISTS(SELECT 1 FROM file_location f JOIN file_ref x ON x.file_id=f.id
                    WHERE f.content_id=b.id AND f.status='ok' AND x.active=1) ORDER BY b.id LIMIT 128)",
                QString(Perceptual::algorithm), cursor);
            while (rows.next())
            {
                batch.emplaceBack(rows.number(), rows.number(1));
            }
        }
        if (batch.isEmpty())
        {
            break;
        }
        cursor = batch.constLast().id;
        QList<Pending> pending;
        for (qsizetype i = 0; i < batch.size() && !control.pause; ++i)
        {
            const auto &entry = batch.at(i);
            if (entry.hash < 0)
            {
                pending.emplaceBack(i, activeFiles(db, entry.id));
            }
            else
            {
                ++control.skipped;
            }
        }
        if (!pending.isEmpty())
        {
            QtConcurrent::blockingMap(&readers, pending, [&](Pending &item)
            {
                calculate(item, control);
            });
            // 只写回完成的指纹，暂停后仍能复用。按内容编号合并，保持候选顺序和截断位置稳定。
            Transaction tx(db);
            for (const auto &item : std::as_const(pending))
            {
                if (item.hash)
                {
                    auto &entry = batch[item.index];
                    entry.hash = *item.hash;
                    Query(db, "INSERT OR IGNORE INTO fingerprint VALUES(?,?,?)",
                        entry.id, QString(Perceptual::algorithm), entry.hash).next();
                }
                else if (!control.pause)
                {
                    ++unavailable;
                }
            }
            tx.commit();
        }
        for (const auto &entry : std::as_const(batch))
        {
            if (entry.hash >= 0)
            {
                entries.append(entry);
            }
        }
    }
    return entries;
}
}

SimilarityResult findSimilar(const QString &database, ScanControl &control)
{
    Database db(database);
    db.enableStatementCache();
    SimilarityResult result;
    const auto entries = indexImages(db, control, result.unavailable);
    QSet<QPair<qint64, qint64>> reviewed;
    Query rows(db, "SELECT a,b FROM similarity_review WHERE algorithm=?", QString(Perceptual::algorithm));
    while (!control.pause && rows.next())
    {
        reviewed.insert(qMakePair(rows.number(), rows.number(1)));
    }
    // 距离至多 7 的两个哈希拆成八段后至少一段相同，分桶不会漏掉阈值内的组合。
    static_assert(Perceptual::threshold < 8);
    std::array<QList<int>, 8 * 256> buckets;
    QList<int> seen(entries.size(), -1);
    for (int i = 0; i < entries.size() && !control.pause; ++i)
    {
        const auto current = entries.at(i);
        for (int band = 0; band < 8; ++band)
        {
            auto &bucket = buckets[band * 256 + ((current.hash >> (8 * band)) & 255)];
            for (const int j : std::as_const(bucket))
            {
                if (seen.at(j) == i)
                {
                    continue;
                }
                seen[j] = i;
                const auto other = entries.at(j);
                const auto distance = std::popcount(quint64(current.hash ^ other.hash));
                if (distance <= Perceptual::threshold && !reviewed.contains(qMakePair(other.id, current.id)))
                {
                    result.pairs.emplaceBack(other.id, current.id, distance);
                    if (result.pairs.size() >= 1000)
                    {
                        result.limited = true;
                        return result;
                    }
                }
            }
            bucket << i;
        }
    }
    return result;
}

void rememberPair(Database &db, const SimilarPair &pair, const QString &decision)
{
    Query(db, "INSERT OR REPLACE INTO similarity_review VALUES(?,?,?,?,?,?)",
        pair.a, pair.b, QString(Perceptual::algorithm), pair.distance, decision,
        QDateTime::currentMSecsSinceEpoch()).next();
}
