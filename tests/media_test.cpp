#include "image/Ugoira.h"
#include <archive.h>
#include <archive_entry.h>
#include <QBuffer>
#include <QTest>

namespace
{
const QByteArray timeline = R"([{"file":"b.png","delay":70},{"file":"a.png","delay":120},{"file":"c.png","delay":210}])";

QByteArray bundle(const QByteArray &last = "c.png")
{
    QByteArray bytes(16384, '\0');
    size_t used = 0;
    auto *zip = archive_write_new();
    archive_write_set_format_zip(zip);
    archive_write_open_memory(zip, bytes.data(), bytes.size(), &used);
    const QList<QByteArray> names =
    {
        "a.png", "b.png", last
    };
    int n = 0;
    for (const auto &name : names)
    {
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        QImage image(63, 49, QImage::Format_RGB32);
        image.fill(QColor::fromHsv(n++ * 120, 255, 255));
        image.save(&buffer, "PNG");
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
    void frames()
    {
        const auto zip = bundle();
        const auto animation = Ugoira::open(zip, timeline);
        QCOMPARE(animation.duration, 400);
        QCOMPARE(animation.frames.at(1).delay, 120);
        QCOMPARE(animation.image(0).pixelColor(0, 0), QColor(Qt::green));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::open(bundle("../c.png"), timeline));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::open(bundle("b.png"), timeline));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::open(zip, QByteArray(timeline).replace("70", "0")));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Ugoira::open(zip.left(100), timeline));
    }
};

QTEST_GUILESS_MAIN(MediaTest)
#include "media_test.moc"
