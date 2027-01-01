#include "Perceptual.h"

#include <array>
#include <cmath>
#include <numbers>

std::optional<qint64> Perceptual::hash(const QImage &thumbnail)
{
    if (thumbnail.size() != QSize(32, 32))
    {
        return std::nullopt;
    }
    static const auto basis = []()
    {
        std::array<std::array<double, 32>, 8> table;
        for (int k = 0; k < 8; ++k)
        {
            for (int x = 0; x < 32; ++x)
            {
                table[k][x] = std::cos(std::numbers::pi * (x + 0.5) * k / 32) * (k ? 1 : std::sqrt(0.5));
            }
        }
        return table;
    }();
    const auto image = thumbnail.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    double rows[32][8] =
    {
    };
    for (int y = 0; y < 32; ++y)
    {
        const auto *pixels = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < 32; ++x)
        {
            // 预乘色合成到白底，透明区域的隐藏颜色不参与比较。
            const auto gray = qGray(pixels[x]) + 255 - qAlpha(pixels[x]);
            for (int u = 0; u < 8; ++u)
            {
                rows[y][u] += gray * basis[u][x];
            }
        }
    }
    std::array<double, 63> low;
    double peak = 0;
    for (int i = 1; i < 64; ++i)
    {
        double sum = 0;
        for (int y = 0; y < 32; ++y)
        {
            sum += rows[y][i % 8] * basis[i / 8][y];
        }
        low[i - 1] = std::round(sum);
        peak = std::max(peak, std::abs(sum));
    }
    // 去掉直流分量。纯色图无可比较结构，避免形成巨大的无效候选组。
    if (peak < 1)
    {
        return std::nullopt;
    }
    auto sorted = low;
    std::nth_element(sorted.begin(), sorted.begin() + 31, sorted.end());
    qint64 result = 0;
    for (const auto value : low)
    {
        result = (result << 1) | (value > sorted[31]);
    }
    return result;
}
