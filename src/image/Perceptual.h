#pragma once

#include <QImage>
#include <optional>

namespace Perceptual
{
inline constexpr auto algorithm = "pHash-DCT32-v1";
inline constexpr int threshold = 7;
std::optional<qint64> hash(const QImage &thumbnail);
}
