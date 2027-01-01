#include "Ugoira.h"

#include <archive.h>
#include <archive_entry.h>
#include <QBuffer>
#include <QFile>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <memory>
#include <stdexcept>

namespace Ugoira
{
namespace
{
[[noreturn]] void invalid(const QString &message)
{
    throw std::runtime_error(message.toStdString());
}

constexpr int maxZip = 256 << 20;
constexpr int maxTable = 2 << 20;

auto zipReader(const QByteArray &zip)
{
    std::unique_ptr<struct archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    auto *input = reader.get();
    if (!input || zip.size() > maxZip || archive_read_support_format_zip_seekable(input) != ARCHIVE_OK
        || archive_read_open_memory(input, zip.constData(), zip.size()) != ARCHIVE_OK)
    {
        invalid("无法读取 ZIP 中央目录。");
    }
    return reader;
}

QByteArray member(struct archive *input, archive_entry *entry, int limit)
{
    const auto length = archive_entry_size(entry);
    if (archive_entry_filetype(entry) != AE_IFREG || archive_entry_is_encrypted(entry)
        || archive_entry_hardlink(entry) || archive_entry_symlink(entry) || length < 1 || length > limit)
    {
        invalid("ZIP 成员类型或大小异常。");
    }
    QByteArray bytes(length, Qt::Uninitialized);
    char extra;
    if (archive_read_data(input, bytes.data(), length) != length || archive_read_data(input, &extra, 1) != 0)
    {
        invalid("ZIP 成员损坏或长度不符。");
    }
    return bytes;
}
}

QByteArray embeddedTimeline(const QByteArray &zip)
{
    auto reader = zipReader(zip);
    archive_entry *entry = nullptr;
    int status;
    while ((status = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK)
    {
        if (QString::fromUtf8(archive_entry_pathname_utf8(entry)) == "animation.json")
        {
            return member(reader.get(), entry, maxTable);
        }
    }
    if (status != ARCHIVE_EOF)
    {
        invalid("ZIP 成员读取失败。");
    }
    return QByteArray();
}

QJsonArray frames(const QByteArray &timeline)
{
    const auto doc = QJsonDocument::fromJson(timeline);
    const auto object = doc.object();
    const auto info = object.value("ugoiraInfo").toObject(object.value("body").toObject(object));
    return doc.isArray() ? doc.array() : info.value("frames").toArray();
}

QByteArray read(const QString &path, bool timeline)
{
    const auto limit = timeline ? maxTable : maxZip;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > limit)
    {
        invalid("文件不可读、为空或超过容量限制 · " + path);
    }
    const auto bytes = file.read(limit + 1);
    if (file.error() != QFile::NoError || bytes.size() != file.size() || bytes.size() > limit)
    {
        invalid("文件读取不完整 · " + path);
    }
    return bytes;
}

Animation schedule(const QJsonArray &array)
{
    if (array.isEmpty() || array.size() > 10000)
    {
        invalid("时间表需要 1 到 10000 帧。");
    }
    Animation result;
    QSet<QString> names;
    static const QRegularExpression pattern(R"(\A[A-Za-z0-9_-]{1,128}\.(?:jpe?g|png|webp)\z)",
        QRegularExpression::CaseInsensitiveOption);
    for (const auto &item : array)
    {
        auto &frame = result.frames.emplaceBack();
        frame.name = item.toObject().value("file").toString();
        frame.delay = item.toObject().value("delay").toInt();
        if (!pattern.match(frame.name).hasMatch() || names.contains(frame.name.toCaseFolded())
            || frame.delay < 1 || frame.delay > 60000)
        {
            invalid(QString("时间表第 %1 帧名称、重复项或延时异常 · %2").arg(result.frames.size()).arg(frame.name.left(130)));
        }
        names.insert(frame.name.toCaseFolded());
        result.duration += frame.delay;
    }
    return result;
}

QImage Animation::image(int index) const
{
    QBuffer buffer;
    buffer.setData(frames.at(index).data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const auto format = reader.format();
    const auto dimensions = reader.size();
    if ((format != "jpeg" && format != "png" && format != "webp") || dimensions.isEmpty()
        || qint64(dimensions.width()) * dimensions.height() > 32000000 || reader.imageCount() > 1)
    {
        invalid("帧的格式或尺寸异常 · " + frames.at(index).name);
    }
    const auto decoded = reader.read();
    if (decoded.isNull() || (!size.isEmpty() && size != decoded.size()))
    {
        invalid("无法解码或帧尺寸不一致 · " + frames.at(index).name);
    }
    return decoded;
}

QByteArray Animation::pack(const QByteArray &metadata, const std::atomic_bool *stop) const
{
    // 只写入已核验的帧，直接复制 JPEG / PNG / WebP 字节，避免再次编码或解压到磁盘。
    qsizetype capacity = metadata.size() + 1024;
    for (const auto &frame : frames)
    {
        capacity += frame.data.size() + 2 * frame.name.size() + 256;
    }
    if (metadata.isEmpty() || metadata.size() > maxTable)
    {
        invalid("内嵌动图时间表大小异常。");
    }
    QByteArray bytes(qMin<qsizetype>(capacity, maxZip), Qt::Uninitialized);
    size_t used = 0;
    std::unique_ptr<struct archive, decltype(&archive_write_free)> writer(archive_write_new(), archive_write_free);
    auto *out = writer.get();
    if (!out || archive_write_set_format_zip(out) != ARCHIVE_OK
        || archive_write_zip_set_compression_store(out) != ARCHIVE_OK
        || archive_write_open_memory(out, bytes.data(), bytes.size(), &used) != ARCHIVE_OK)
    {
        invalid("无法创建动图 ZIP。");
    }
    const auto add = [&](const QByteArray &name, const QByteArray &data)
    {
        if (stop && *stop)
        {
            invalid("已取消");
        }
        std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), archive_entry_free);
        archive_entry_set_pathname(entry.get(), name.constData());
        archive_entry_set_filetype(entry.get(), AE_IFREG);
        archive_entry_set_perm(entry.get(), 0644);
        archive_entry_set_size(entry.get(), data.size());
        if (archive_write_header(out, entry.get()) != ARCHIVE_OK
            || archive_write_data(out, data.constData(), data.size()) != data.size())
        {
            invalid("写入动图 ZIP 失败或超过容量限制。");
        }
    };
    for (const auto &frame : frames)
    {
        add(frame.name.toLatin1(), frame.data);
    }
    add("animation.json", metadata);
    if (archive_write_close(out) != ARCHIVE_OK)
    {
        invalid("无法完成动图 ZIP，请检查容量限制。");
    }
    bytes.truncate(qsizetype(used));
    return bytes;
}

Animation open(const QByteArray &zip, const QByteArray &timeline, const std::atomic_bool *stop)
{
    if (zip.size() > maxZip || timeline.size() > maxTable)
    {
        invalid("原包或时间表过大。");
    }
    const auto table = frames(timeline);
    auto result = schedule(table);
    QHash<QString, int> order;
    for (int i = 0; i < result.frames.size(); ++i)
    {
        order.insert(result.frames.at(i).name, i);
    }
    // 只在内存里读取时间表明确列出的普通成员，磁盘路径从不使用 ZIP 内部名称。
    auto reader = zipReader(zip);
    auto *input = reader.get();
    bool embedded = false;
    archive_entry *entry = nullptr;
    qint64 total = 0;
    int status;
    while ((status = archive_read_next_header(input, &entry)) == ARCHIVE_OK)
    {
        if (stop && *stop)
        {
            invalid("已取消");
        }
        const auto name = QString::fromUtf8(archive_entry_pathname_utf8(entry));
        // 下载器会在原帧旁附带一份 animation.json，不能让两份帧表指向不同的内容。
        if (name == "animation.json" && !embedded)
        {
            if (frames(member(input, entry, maxTable)) != table)
            {
                invalid("内嵌帧表与所选时间表不一致。");
            }
            embedded = true;
            continue;
        }
        const auto index = order.value(name, -1);
        if (index < 0 || archive_entry_size(entry) > (512 << 20) - total)
        {
            invalid("ZIP 成员越界、重复、未登记或大小异常 · " + name.left(130));
        }
        order.remove(name);
        result.frames[index].data = member(input, entry, 32 << 20);
        total += result.frames.at(index).data.size();
        result.size = result.image(index).size();
    }
    if (status != ARCHIVE_EOF)
    {
        invalid("ZIP 成员读取失败。");
    }
    if (!order.isEmpty())
    {
        invalid("原包缺帧 · " + order.constBegin().key());
    }
    return result;
}
}
