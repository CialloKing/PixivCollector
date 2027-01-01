#include "Convert.h"
#include "library/Content.h"
#include "library/Recognition.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <webp/encode.h>
#include <webp/mux.h>

namespace Ugoira
{
namespace
{
void check(const std::atomic_bool &stop)
{
    if (stop)
    {
        throw std::runtime_error("已取消");
    }
}

void webp(const Animation &animation, const QString &dest, const std::atomic_bool &stop)
{
    std::unique_ptr<WebPMux, decltype(&WebPMuxDelete)> mux(WebPMuxNew(), WebPMuxDelete);
    const WebPMuxAnimParams params = WebPMuxAnimParams();
    if (WebPMuxSetAnimationParams(mux.get(), &params) != WEBP_MUX_OK)
    {
        throw std::runtime_error("无法初始化 Animated WebP。");
    }
    for (int i = 0; i < animation.frames.size(); ++i)
    {
        check(stop);
        const auto rgba = animation.image(i).convertToFormat(QImage::Format_RGBA8888);
        uint8_t *encoded = nullptr;
        WebPMuxFrameInfo frame = WebPMuxFrameInfo();
        frame.bitstream.size = WebPEncodeLosslessRGBA(rgba.constBits(), rgba.width(), rgba.height(),
            int(rgba.bytesPerLine()), &encoded);
        frame.bitstream.bytes = encoded;
        frame.duration = animation.frames.at(i).delay;
        frame.id = WEBP_CHUNK_ANMF;
        frame.blend_method = WEBP_MUX_NO_BLEND;
        const auto status = WebPMuxPushFrame(mux.get(), &frame, 1);
        WebPFree(encoded);
        if (status != WEBP_MUX_OK)
        {
            throw std::runtime_error("WebP 帧编码失败。");
        }
    }
    WebPData data = WebPData();
    if (WebPMuxAssemble(mux.get(), &data) != WEBP_MUX_OK)
    {
        throw std::runtime_error("WebP 合成失败。");
    }
    QFile output(dest);
    const bool ok = output.open(QIODevice::WriteOnly | QIODevice::NewOnly)
        && output.write(reinterpret_cast<const char *>(data.bytes), data.size) == qint64(data.size) && output.flush();
    WebPDataClear(&data);
    if (!ok)
    {
        throw std::runtime_error("WebP 写入失败。");
    }
}

bool prepare(const Animation &animation, const QDir &temp, const std::atomic_bool &stop)
{
    // 仅向 FFmpeg 提供程序生成的相对路径和已解码的 PNG，避免信任包内路径或指令。
    QFile list(temp.filePath("frames.txt"));
    if (!list.open(QIODevice::WriteOnly | QIODevice::NewOnly))
    {
        throw std::runtime_error("无法创建转换清单。");
    }
    bool alpha = false;
    for (int i = 0; i < animation.frames.size(); ++i)
    {
        check(stop);
        const auto name = QString::number(i) + ".png";
        const auto entry = "file " + name.toLatin1() + "\noption framerate 1000\nduration "
            + QByteArray::number(animation.frames.at(i).delay / 1000., 'f', 3) + "\n";
        const auto image = animation.image(i);
        alpha |= image.hasAlphaChannel();
        if (!image.save(temp.filePath(name)) || list.write(entry) != entry.size())
        {
            throw std::runtime_error("无法暂存帧，检查输出盘空间。");
        }
    }
    if (!list.flush())
    {
        throw std::runtime_error("无法写入转换清单。");
    }
    return alpha;
}

struct Conversion
{
    Database &db;
    const Media &asset;
    const std::atomic_bool &stop;
    const QString &scratch;
    Animation animation;
    std::unique_ptr<QTemporaryDir> frames;
    bool alpha = false;

    QStringList encode(const QString &format, const QString &staged, const QString &directory);
    void write(const QStringList &paths, const QString &format, const Root &root = Root());
};

QStringList Conversion::encode(const QString &format, const QString &staged, const QString &directory)
{
    auto exe = QDir(QCoreApplication::applicationDirPath()).filePath("ffmpeg.exe");
    if (!QFileInfo::exists(exe))
    {
        exe = QStandardPaths::findExecutable("ffmpeg.exe");
    }
    if (exe.isEmpty())
    {
        throw std::runtime_error("找不到 ffmpeg.exe，请检查程序目录或 PATH。");
    }
    // 同时生成多种格式只暂存一次 PNG，最终成品仍各自在目标卷提交。
    if (!frames)
    {
        const QDir base(scratch.isEmpty() ? directory : scratch);
        auto temp = std::make_unique<QTemporaryDir>(base.filePath(".pixivcollector-export-XXXXXX"));
        if (!temp->isValid())
        {
            throw std::runtime_error("无法创建临时帧目录。");
        }
        alpha = prepare(animation, QDir(temp->path()), stop);
        frames = std::move(temp);
    }
    QStringList args;
    args << "-nostdin" << "-v" << "error" << "-n" << "-f" << "concat" << "-safe" << "0"
        << "-i" << "frames.txt" << "-fps_mode" << "passthrough" << "-enc_time_base" << "1/1000";
    const int last = animation.frames.last().delay;
    if (format == "gif")
    {
        // 逐帧使用独立色表，避免跨帧抢占颜色和积压整段解码图像。透明帧需留一个色位。
        const auto filter = QString("split[a][b];[a]palettegen=stats_mode=single:max_colors=256:"
            "reserve_transparent=%1[p];[b][p]paletteuse=new=1:dither=sierra3").arg(int(alpha));
        const auto ticks = (animation.duration + 5) / 10 - (animation.duration - last + 5) / 10;
        args << "-vf" << filter << "-gifflags" << "0" << "-global_palette" << "0" << "-loop" << "0"
            << "-final_delay" << QString::number(qMax(1, ticks));
    }
    else if (format == "apng")
    {
        args << "-plays" << "0" << "-final_delay" << QString::number(last) + "/1000";
    }
    else
    {
        if (format == "mp4")
        {
            args << "-c:v" << "libx264" << "-bf" << "0" << "-video_track_timescale" << "1000";
        }
        else
        {
            args << "-c:v" << "libvpx-vp9" << "-lag-in-frames" << "0";
        }
        // 最后一帧没有下一时间戳作参考，必须单独写入原始持续时间。
        args << "-vf" << "pad=ceil(iw/2)*2:ceil(ih/2)*2,format=yuv420p"
            << "-bsf:v" << QString("setts=duration=if(eq(N\\,%1)\\,%2\\,NEXT_PTS-PTS)")
                .arg(animation.frames.size() - 1).arg(last);
    }
    args << staged;
    QProcess process;
    process.setWorkingDirectory(frames->path());
    process.start(exe, args);
    if (!process.waitForStarted())
    {
        throw std::runtime_error("无法启动 FFmpeg。");
    }
    while (!process.waitForFinished(100) && process.state() != QProcess::NotRunning)
    {
        if (stop)
        {
            process.kill();
            process.waitForFinished();
            check(stop);
        }
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode())
    {
        throw std::runtime_error(("FFmpeg 转换失败 · " + process.readAllStandardError().left(512)).toStdString());
    }
    args.last() = "output." + format;
    return args;
}
}

QStringList conversionFormats()
{
    return QStringList() << "webp" << "gif" << "apng" << "webm" << "mp4";
}

QStringList formats()
{
    return conversionFormats() << "zip";
}

QStringList selectedFormats(const QJsonValue &value)
{
    if (!value.isUndefined() && !value.isArray())
    {
        throw std::invalid_argument("动图转换格式应为数组。");
    }
    const auto allowed = conversionFormats();
    QStringList result;
    for (const auto &item : value.toArray())
    {
        const auto format = item.toString();
        if (!allowed.contains(format) || result.contains(format))
        {
            throw std::invalid_argument("动图转换格式无效或重复。");
        }
        result << format;
    }
    return result;
}

QStringList targets(const Media &asset, const QString &directory, const QString &format)
{
    if (!formats().contains(format) || asset.kind != "ugoira" || !validPid(asset.pid) || directory.isEmpty())
    {
        throw std::invalid_argument("无效的格式、原包或导出目录。");
    }
    const auto name = QString("%1_ugoira_%2.%3").arg(asset.pid).arg(asset.id).arg(format);
    QStringList files;
    files << QDir(directory).absoluteFilePath(name);
    if (format == "zip")
    {
        files << files.first() + ".frames.json";
    }
    return files;
}

void Conversion::write(const QStringList &paths, const QString &format, const Root &root)
{
    check(stop);
    const auto directory = QFileInfo(paths.first()).absolutePath();
    const auto identity = directoryIdentity(directory);
    if (identity.isEmpty() || std::any_of(paths.cbegin(), paths.cend(), [](const QString &path)
        {
            return QFileInfo::exists(path);
        }))
    {
        throw std::runtime_error("目标冲突或目录离线。");
    }
    if (animation.frames.isEmpty())
    {
        animation = load(asset, &stop);
    }
    QTemporaryDir temp(QDir(directory).filePath(".pixivcollector-export-XXXXXX"));
    if (!temp.isValid())
    {
        throw std::runtime_error("无法在输出目录创建暂存区。");
    }
    Media output;
    output.kind = "export";
    output.parent = asset.id;
    output.work = asset.work;
    output.file.page = 0;
    output.file.size = animation.size;
    output.details.insert("format", format);
    output.details.insert("duration", animation.duration);
    const auto staged = temp.filePath("output." + format);
    if (format == "zip")
    {
        if (!QFile::copy(asset.file.path(), staged) || fileDigest(staged) != asset.file.hash
            || !QFile::copy(table(asset).path(), staged + ".frames.json")
            || fileDigest(staged + ".frames.json") != table(asset).hash)
        {
            throw std::runtime_error("原样导出校验失败。");
        }
        output.details.insert("timelineHash", table(asset).hash);
    }
    else if (format == "webp")
    {
        webp(animation, staged, stop);
        output.details.insert("lossless", true);
    }
    else
    {
        const auto args = encode(format, staged, directory);
        output.details.insert("args", QJsonArray::fromStringList(args));
        if (format == "webm" || format == "mp4")
        {
            auto &size = output.file.size;
            size += QSize(size.width() % 2, size.height() % 2);
        }
    }
    output.file.hash = fileDigest(staged);
    output.file.root = root.path;
    output.file.relative = root.id ? QDir(root.path).relativeFilePath(paths.first()) : paths.first();
    check(stop);
    if (!QFileInfo(staged).size() || identity != directoryIdentity(directory)
        || (root.id && checkedPath(root, output.file.relative) != paths.first()))
    {
        throw std::runtime_error("输出为空或目录已变化。");
    }
    Transaction tx(db);
    const auto stamp = fileStamp(staged);
    const auto tableStamp = format == "zip" ? fileStamp(staged + ".frames.json") : QString();
    if (!QFile::rename(staged, paths.first()))
    {
        throw std::runtime_error("无法提交导出文件，请检查同名文件。");
    }
    try
    {
        if (format == "zip" && !QFile::rename(staged + ".frames.json", paths.last()))
        {
            throw std::runtime_error("时间表目标冲突。");
        }
        output.file.stamp = stamp;
        if (root.id)
        {
            // 文件被移走后允许补做，不能留下同一原包的失效记录。
            Query(db, "DELETE FROM media WHERE kind='export' AND parent=? AND root_id=? AND path=?",
                asset.id, root.id, output.file.relative).next();
        }
        recordMedia(db, output, root.id);
        if (!root.id)
        {
            // 下载任务在所有格式处理后统一写一次可选的作品档案。
            updateManifest(db, asset.work);
        }
        tx.commit();
    }
    catch (...)
    {
        // 只回滚本次从暂存目录移出的文件，不能删除并发创建的同名文件。
        if (!stamp.isEmpty() && fileStamp(paths.first()) == stamp)
        {
            QFile::remove(paths.first());
        }
        if (!tableStamp.isEmpty() && fileStamp(paths.last()) == tableStamp)
        {
            QFile::remove(paths.last());
        }
        throw;
    }
}

void convert(Database &db, const Media &asset, const QString &directory, const QString &format,
    const std::atomic_bool &stop, const QString &scratch)
{
    Conversion conversion(db, asset, stop, scratch);
    conversion.write(targets(asset, directory, format), format);
}

void convertDownload(Database &db, qint64 work, const Root &root, const QString &relative,
    const QJsonValue &formats, const std::atomic_bool &stop, const QString &scratch)
{
    const auto existing = versions(db, work);
    const auto current = std::find_if(existing.cbegin(), existing.cend(), [](const Media &item)
    {
        return item.kind == "ugoira" && item.preferred;
    });
    if (current == existing.cend())
    {
        throw std::runtime_error("找不到已归档的动图。");
    }
    Conversion conversion(db, *current, stop, scratch);
    QStringList failures;
    for (const auto &format : selectedFormats(formats))
    {
        check(stop);
        const auto target = relative.left(relative.lastIndexOf('.') + 1) + format;
        if (std::any_of(existing.cbegin(), existing.cend(), [&](const Media &item)
            {
                return item.parent == current->id && item.root == root.id && item.file.relative == target
                    && item.details.value("format") == format && verified(item.file);
            }))
        {
            continue;
        }
        try
        {
            conversion.write(QStringList() << checkedPath(root, target), format, root);
        }
        catch (const std::exception &e)
        {
            check(stop);
            failures << format.toUpper() + " · " + QString::fromUtf8(e.what());
        }
    }
    if (!failures.isEmpty())
    {
        throw std::runtime_error(failures.join(" / ").toStdString());
    }
}
}
