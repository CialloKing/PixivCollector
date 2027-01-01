#include "Similarity.h"
#include "image/Tile.h"

#include <QDateTime>
#include <QSet>
#include <array>
#include <bit>

namespace
{
struct Entry
{
    qint64 id;
    qint64 hash;
};

std::optional<qint64> calculate(Database &db, qint64 id)
{
    for (const auto &copy : copies(db, id))
    {
        if (copy.activeCount() && verified(copy.file))
        {
            const auto image = decodeTile(copy.file, QRect(QPoint(), copy.file.size), QSize(32, 32));
            if (!image.isNull())
            {
                return Perceptual::hash(image);
            }
        }
    }
    return std::nullopt;
}

QList<Entry> indexImages(Database &db, ScanControl &control, int &unavailable)
{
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
        QList<Entry> added;
        for (auto entry : batch)
        {
            if (control.pause)
            {
                break;
            }
            cursor = entry.id;
            if (entry.hash < 0)
            {
                const auto value = calculate(db, entry.id);
                ++control.processed;
                if (!value)
                {
                    ++unavailable;
                    continue;
                }
                entry.hash = *value;
                added << entry;
            }
            else
            {
                ++control.skipped;
            }
            entries << entry;
        }
        if (!added.isEmpty())
        {
            Transaction tx(db);
            for (const auto &entry : added)
            {
                Query(db, "INSERT OR IGNORE INTO fingerprint VALUES(?,?,?)",
                    entry.id, QString(Perceptual::algorithm), entry.hash).next();
            }
            tx.commit();
        }
    }
    return entries;
}
}

SimilarityResult findSimilar(const QString &database, ScanControl &control)
{
    Database db(database);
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
