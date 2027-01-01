#include "Tile.h"

#include <QFile>
#include <QDir>
#include <QImageReader>
#include <QScopeGuard>
#include <qt_windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <webp/decode.h>

namespace
{
using Microsoft::WRL::ComPtr;

QImage decodeWebP(const QString &path, QRect region, QSize output)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
    {
        return QImage();
    }
    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config))
    {
        return QImage();
    }
    auto *data = input.map(0, input.size());
    if (!data)
    {
        return QImage();
    }
    // WebP 色度采样要求裁剪起点为偶数。向左上扩展再切掉额外的边缘。
    const int dx = region.x() % 2;
    const int dy = region.y() % 2;
    const int extraX = qRound(double(dx) * output.width() / region.width());
    const int extraY = qRound(double(dy) * output.height() / region.height());
    auto &opt = config.options;
    opt.use_cropping = 1;
    opt.crop_left = region.x() - dx;
    opt.crop_top = region.y() - dy;
    opt.crop_width = region.width() + dx;
    opt.crop_height = region.height() + dy;
    opt.use_scaling = 1;
    opt.scaled_width = output.width() + extraX;
    opt.scaled_height = output.height() + extraY;
    QImage image(opt.scaled_width, opt.scaled_height, QImage::Format_RGBA8888);
    config.output.is_external_memory = 1;
    config.output.colorspace = MODE_RGBA;
    config.output.u.RGBA.rgba = image.bits();
    config.output.u.RGBA.stride = int(image.bytesPerLine());
    config.output.u.RGBA.size = image.sizeInBytes();
    const auto status = WebPDecode(data, size_t(input.size()), &config);
    WebPFreeDecBuffer(&config.output);
    if (status != VP8_STATUS_OK)
    {
        return QImage();
    }
    return dx || dy ? image.copy(QRect(QPoint(extraX, extraY), output)) : image;
}

QImage decodeWindows(const QString &path, QRect region, QSize output, int orientation)
{
    const auto init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const auto release = qScopeGuard([init]()
    {
        if (SUCCEEDED(init))
        {
            CoUninitialize();
        }
    });
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
        || FAILED(factory->CreateDecoderFromFilename(QDir::toNativeSeparators(path).toStdWString().c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, &decoder)) || FAILED(decoder->GetFrame(0, &frame)))
    {
        return QImage();
    }
    ComPtr<IWICBitmapSource> source = frame;
    const int flip = (orientation & 1 ? WICBitmapTransformFlipHorizontal : 0)
        | (orientation & 2 ? WICBitmapTransformFlipVertical : 0);
    const int transforms[] =
    {
        flip, orientation & 4 ? WICBitmapTransformRotate90 : 0
    };
    for (const int transform : transforms)
    {
        if (transform)
        {
            ComPtr<IWICBitmapFlipRotator> rotate;
            if (FAILED(factory->CreateBitmapFlipRotator(&rotate))
                || FAILED(rotate->Initialize(source.Get(), WICBitmapTransformOptions(transform))))
            {
                return QImage();
            }
            source = rotate;
        }
    }
    // WIC 的各级变换是延迟读取的，裁剪在缩放及像素格式转换之前。
    WICRect rect =
    {
        region.x(), region.y(), region.width(), region.height()
    };
    ComPtr<IWICBitmapClipper> clip;
    if (FAILED(factory->CreateBitmapClipper(&clip)) || FAILED(clip->Initialize(source.Get(), &rect)))
    {
        return QImage();
    }
    source = clip;
    if (region.size() != output)
    {
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(factory->CreateBitmapScaler(&scaler))
            || FAILED(scaler->Initialize(source.Get(), output.width(), output.height(), WICBitmapInterpolationModeFant)))
        {
            return QImage();
        }
        source = scaler;
    }
    ComPtr<IWICBitmapSource> result;
    QImage image(output, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull() || FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, source.Get(), &result))
        || FAILED(result->CopyPixels(nullptr, UINT(image.bytesPerLine()), UINT(image.sizeInBytes()), image.bits())))
    {
        return QImage();
    }
    return image;
}
}

QSize orientedSize(QImageReader &reader)
{
    auto size = reader.size();
    if (reader.transformation() & QImageIOHandler::TransformationRotate90)
    {
        size.transpose();
    }
    return size;
}

QImage decodeTile(const Location &file, QRect region, QSize output)
{
    if (!file.available() || region.isEmpty() || output.isEmpty() || output.width() > 2048
        || output.height() > 2048 || !QRect(QPoint(), file.size).contains(region))
    {
        return QImage();
    }
    QImageReader reader(file.path());
    reader.setDecideFormatFromContent(true);
    auto image = reader.format() == "webp" ? decodeWebP(file.path(), region, output)
        : decodeWindows(file.path(), region, output, int(reader.transformation()));
    return file.available() ? image : QImage();
}
