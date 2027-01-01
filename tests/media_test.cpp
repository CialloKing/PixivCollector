#include "image/Ugoira.h"
#include "archive/Backup.h"
#include "library/Scan.h"
#include "image/Convert.h"
#include "library/Content.h"
#include <QStandardPaths>
#include "library/Animation.h"
#include "download/Archive.h"
#include <QDir>
#include <QImageReader>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <archive.h>
#include <archive_entry.h>
#include <QBuffer>
#include <QTest>

namespace
{
const QByteArray timeline = R"([{"file":"b.png","delay":70},{"file":"a.png","delay":120},{"file":"c.png","delay":210}])";

QByteArray bundle(const QByteArray &last = "c.png", const QByteArray &meta = QByteArray())
{
    QByteArray bytes(16384, '\0');
    size_t used = 0;
    auto *zip = archive_write_new();
    archive_write_set_format_zip(zip);
    archive_write_open_memory(zip, bytes.data(), bytes.size(), &used);
    QList<QByteArray> names =
    {
        "a.png", "b.png", last
    };
    if (!meta.isEmpty())
    {
        names << "animation.json";
    }
    int n = 0;
    for (const auto &name : names)
    {
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        if (name == "animation.json")
        {
            buffer.write(meta);
        }
        else
        {
            QImage image(63, 49, QImage::Format_RGB32);
            image.fill(QColor::fromHsv(n++ * 120, 255, 255));
            image.save(&buffer, "PNG");
        }
        auto *entry = archive_entry_new();
        archive_entry_set_pathname(entry, name);
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_size(entry, buffer.size());
        archive_write_header(zip, entry);
        archive_write_data(zip, buffer.data().constData(), buffer.size());
        archive_entry_free(entry);
    }
    archive_write_free(zip);
    return bytes.left(used);
}
}

class MediaTest : public QObject
{
    Q_OBJECT
private slots:
    void conversions()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("media.db"));
        QDir(dir.path()).mkdir("原件");
        library.addRoot(dir.filePath("原件"));
        auto &db = library.database();
        Ugoira::save(db, library.roots().first(), "42", QString(), bundle(), timeline, "local");
        const auto asset = versions(db).first();
        std::atomic_bool stop = true;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::convert(db, asset, dir.path(), "webp", stop));
        stop = false;
        for (const auto &format : Ugoira::formats())
        {
            if (format != "zip" && format != "webp" && QStandardPaths::findExecutable("ffmpeg.exe").isEmpty())
            {
                continue;
            }
            Ugoira::convert(db, asset, dir.path(), format, stop);
            const auto paths = Ugoira::targets(asset, dir.path(), format);
            QVERIFY(QFileInfo(paths.first()).size() > 0);
            if (format == "zip")
            {
                QCOMPARE(fileDigest(paths.first()), asset.file.hash);
                QCOMPARE(Ugoira::read(paths.last(), true), timeline);
            }
            if (format == "gif")
            {
                QImageReader gif(paths.first());
                const auto original = Ugoira::load(asset);
                QCOMPARE(gif.imageCount(), original.frames.size());
                for (int i = 0; i < gif.imageCount(); ++i)
                {
                    const auto frame = gif.read();
                    QCOMPARE(frame.size(), original.size);
                    QCOMPARE(frame.pixelColor(0, 0), original.image(i).pixelColor(0, 0));
                    QCOMPARE(gif.nextImageDelay(), original.frames.at(i).delay);
                }
            }
        }
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::convert(db, asset, dir.path(), "webp", stop));
        QVERIFY(verified(asset.file) && verified(Ugoira::table(asset)));
        QCOMPARE(library.gallery().cards.size(), 1);
    }

    void archiveFrames_data()
    {
        QTest::addColumn<bool>("embed");
        QTest::newRow("default") << true;
        QTest::newRow("original") << false;
    }

    void archiveFrames()
    {
        QFETCH(bool, embed);
        QTemporaryDir dir;
        QDir(dir.path()).mkdir("原件");
        Library library(dir.filePath("media.db"));
        library.accounts().verify(library.accounts().begin(), "42", "甲");
        Tasks tasks(library);
        auto options = decode(R"({"input":{"11":[]},"mode":"直接下载","pattern":"动图/画师_pid{pid}.{ext}"})");
        QDir(dir.path()).mkdir("原件/动图");
        const auto stem = dir.filePath("原件/动图/画师_pid11");
        const bool convert = embed && !QStandardPaths::findExecutable("ffmpeg.exe").isEmpty();
        const auto gif = stem + ".gif";
        if (convert)
        {
            options.insert("ugoiraFormats", QJsonArray::fromStringList(QStringList() << "gif" << "webp" << "mp4"));
            storeBytes(gif, "keep");
        }
        if (!embed)
        {
            options.insert("embedTimeline", false);
        }
        tasks.create("作品", "42", library.addRoot(dir.filePath("原件")), options);
        const auto next = [&]()
        {
            return tasks.next(tasks.list().first());
        };
        tasks.receive(next(), decode(R"({"body":{"id":"11","userId":"9","illustType":2,"pageCount":1}})"));
        const auto request = next();
        QVERIFY(request.url.path().endsWith("/ugoira_meta"));
        QJsonObject meta;
        meta.insert("originalSrc", "https://i.pximg.net/img-zip-ugoira/img/11_ugoira63x49.zip");
        meta.insert("frames", QJsonDocument::fromJson(timeline).array());
        QJsonObject response;
        response.insert("body", meta);
        tasks.receive(request, response);
        next();
        Job job;
        job.pid = "11";
        job.id = 1;
        job.run = tasks.list().first();
        job.database = library.databasePath();
        const auto transfer = [](const QUrl &, const QString &path, const QNetworkProxy &, Network::Budget &,
            const QByteArray &, const std::function<void(const QByteArray &)> &)
        {
            storeBytes(path, bundle());
            return Network::Result();
        };
        const auto result = archive(job, transfer);
        QVERIFY2(result.state == Network::Result::Success, qPrintable(result.message));
        if (convert)
        {
            QVERIFY(result.message.contains("GIF"));
            QCOMPARE(Ugoira::read(gif), "keep");
            QVERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE state='failed'").next());
            QVERIFY(QFileInfo(stem + ".webp").size() > 0);
            QVERIFY(QFileInfo(stem + ".mp4").size() > 0);
            QVERIFY(QFile::remove(gif));
            library.database().script("UPDATE task_page SET state='queued'");
            const auto retry = archive(job, transfer);
            QVERIFY2(retry.state == Network::Result::Success && retry.message.isEmpty(), qPrintable(retry.message));
            QVERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE state='reused'").next());
            QCOMPARE(QImageReader(gif).imageCount(), 3);
        }
        const auto card = library.gallery().cards.first();
        QVERIFY(card.animated && !card.incomplete() && card.cover.available());
        const auto asset = versions(library.database()).first();
        QCOMPARE(Ugoira::load(asset).duration, 400);
        const auto zip = Ugoira::read(asset.file.path());
        QCOMPARE(asset.file.hash, Ugoira::hash(zip));
        if (embed)
        {
            const auto json = Ugoira::embeddedTimeline(zip);
            const auto info = QJsonDocument::fromJson(json).object();
            QCOMPARE(info.value("id").toInteger(), 11);
            QCOMPARE(info.value("width").toInt(), 63);
            QCOMPARE(info.value("originalSrc"), meta.value("originalSrc"));
            QCOMPARE(info.value("frames"), meta.value("frames"));
            const auto original = Ugoira::open(bundle(), timeline);
            const auto packed = Ugoira::open(zip, json);
            for (int i = 0; i < packed.frames.size(); ++i)
            {
                QCOMPARE(packed.frames.at(i).data, original.frames.at(i).data);
            }
        }
        else
        {
            QCOMPARE(zip, bundle());
        }
        QFile metaFile(stem + "-meta.json");
        QVERIFY(metaFile.open(QIODevice::ReadOnly));
        const auto data = QJsonDocument::fromJson(metaFile.readAll()).object();
        metaFile.close();
        QCOMPARE(data.value("id").toString(), "11");
        QCOMPARE(data.value("type").toInt(), 2);
        QCOMPARE(data.value("ugoiraInfo").toObject().value("frames").toArray(), QJsonDocument::fromJson(timeline).array());
        ScanControl control;
        QCOMPARE(scanRoot(library.databasePath(), asset.root, true, control).failures, 0);
        QVERIFY(!Query(library.database(), "SELECT 1 FROM file_location").next());
        const auto rebuilt = dir.filePath("rebuilt.db");
        rebuildLibrary(rebuilt, QStringList() << dir.filePath("原件"), control);
        Library restored(rebuilt);
        const auto recovered = versions(restored.database());
        QCOMPARE(recovered.size(), convert ? 4 : 1);
        QVERIFY(!Query(restored.database(), "SELECT 1 FROM file_location").next());
        for (const auto &item : recovered)
        {
            QVERIFY(verified(item.file));
            if (item.kind == "export")
            {
                QCOMPARE(item.parent, recovered.first().id);
            }
        }
        QCOMPARE(Ugoira::load(recovered.first()).duration, 400);
        library.database().script("UPDATE task_page SET state='queued'");
        QCOMPARE(archive(job, transfer).state, Network::Result::Success);
        QCOMPARE(versions(library.database()).size(), convert ? 4 : 1);
        QVERIFY(QFile::remove(Ugoira::table(asset).path()));
        QVERIFY(library.gallery().cards.first().incomplete());
    }

    void frames()
    {
        const auto embedded = R"({"id":42,"frames":)" + timeline + "}";
        const auto packed = bundle("c.png", embedded);
        QCOMPARE(Ugoira::embeddedTimeline(packed), embedded);
        QCOMPARE(Ugoira::open(packed, R"({"ugoiraInfo":)" + embedded + "}").duration, 400);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::open(packed, QByteArray(timeline).replace("70", "71")));
        QTemporaryDir dir;
        Library library(dir.filePath("test.db"));
        QVERIFY(QDir(dir.path()).mkdir("原件"));
        library.addRoot(dir.filePath("原件"));
        const auto root = library.roots().first();
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument,
            Ugoira::save(library.database(), root, "43", QString(), packed, embedded, "local"));
        Ugoira::save(library.database(), root, "42", QString(), packed, embedded, "local");
        QCOMPARE(Ugoira::load(versions(library.database()).first()).duration, 400);
        const auto zip = bundle();
        const auto animation = Ugoira::open(zip, timeline);
        QCOMPARE(animation.duration, 400);
        QCOMPARE(animation.frames.at(1).delay, 120);
        QCOMPARE(animation.image(0).pixelColor(0, 0), QColor(Qt::green));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::open(bundle("../c.png"), timeline));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::open(bundle("b.png"), timeline));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::open(zip, QByteArray(timeline).replace("]",
            R"(,{"file":"missing.png","delay":50}])")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::open(zip, QByteArray(timeline).replace("70", "0")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::open(zip.left(100), timeline));
    }
};

QTEST_GUILESS_MAIN(MediaTest)
#include "media_test.moc"
