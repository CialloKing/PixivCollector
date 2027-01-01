#include "Theme.h"
#include "ControlStyle.h"
#include "Motion.h"
#include "Widgets.h"

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QStyle>
#include <QSvgRenderer>
#include <algorithm>
#include <cmath>

namespace
{
const QHash<QString, QString> paths =
{
    {"search", "M17 10a7 7 0 1 1-14 0 7 7 0 0 1 14 0ZM15 15l6 6"},
    {"left", "M5 4h14q2 0 2 2v12q0 2-2 2H5q-2 0-2-2V6q0-2 2-2ZM9 4v16"},
    {"right", "M5 4h14q2 0 2 2v12q0 2-2 2H5q-2 0-2-2V6q0-2 2-2ZM15 4v16"},
    {"home", "M3 10 12 3l9 7v10H3ZM9 20v-7h6v7"},
    {"images", "M3 5h18v14H3ZM4 16l5-6 5 6 3-3 4 4M16 9h.2"},
    {"heart", "M12 21 4 13C-3 6 7 0 12 7c5-7 15-1 8 6Z"},
    {"clock", "M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0ZM12 7v5l3 2"},
    {"artist", "M4 20l4-1L21 6l-3-3L5 16ZM14 7l3 3M3 21l2-5"},
    {"tag", "M3 4h9l9 9-8 8-10-10ZM8 8h.2"},
    {"folder", "M3 5h7l2 3h9v11H3ZM3 11h18"},
    {"smart", "M10 3l2 6 6 2-6 2-2 6-2-6-6-2 6-2ZM19 3v5m-2.5-2.5h5M19 16v5m-2.5-2.5h5"},
    {"hidden", "M3 3l18 18M9 5q8-1 13 7l-3 4M5 8l-3 4q5 8 13 7M10 10a3 3 0 0 0 4 4"},
    {"unknown", "M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0ZM9 9a3 3 0 1 1 5 2l-2 2v1m0 3v.2"},
    {"add", "M12 4v16M4 12h16"},
    {"download", "M12 3v12m-5-5 5 5 5-5M4 16v4h16v-4"},
    {"follow", "M12 8a4 4 0 1 1-8 0 4 4 0 0 1 8 0ZM2 20q0-5 6-5t6 5m4-13v6m-3-3h6"},
    {"auto", "M3 11a9 9 0 0 1 16-5l2 3m0-5v5h-5M21 13A9 9 0 0 1 5 18l-2-3m0 5v-5h5"},
    {"copies", "M8 8h13v13H8ZM4 16H3V3h13v1"},
    {"alert", "M12 3 2 20h20ZM12 10v4m0 3v.1"},
    {"animation", "M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0ZM10 8l6 4-6 4Z"},
    {"archive", "M3 4h18v4H3ZM5 8v12h14V8m-9 4h4"},
    {"settings", "M4 6h7m4 0h5M4 12h2m4 0h10M4 18h9m4 0h3M15 6a2 2 0 1 1-4 0 2 2 0 0 1 4 0ZM10 12a2 2 0 1 1-4 0 2 2 0 0 1 4 0ZM17 18a2 2 0 1 1-4 0 2 2 0 0 1 4 0Z"},
    {"account", "M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0ZM15 9a3 3 0 1 1-6 0 3 3 0 0 1 6 0ZM6 18q6-7 12 0"},
    {"sort", "M7 4v16m-4-4 4 4 4-4M13 5h8m-8 5h6m-6 5h3"},
    {"filter", "M3 5h18l-7 8v6l-4 2v-8Z"},
    {"grid", "M4 4h6v6H4ZM14 4h6v6h-6ZM4 14h6v6H4ZM14 14h6v6h-6Z"}
};

QPixmap render(QSvgRenderer &svg, QSize size)
{
    // 以高分辨率绘制一次，跨屏时由 Qt 根据目标设备的比例采样。
    QPixmap result(size * 3);
    result.setDevicePixelRatio(3);
    result.fill(Qt::transparent);
    QPainter painter(&result);
    svg.render(&painter, QRectF(QPointF(), size));
    return result;
}

QString sheet(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        qWarning() << "无法加载样式" << path;
        return QString();
    }
    return QString::fromUtf8(file.readAll());
}

// 色板及对比度计算参考 ATRIBOX 的 components/appearance.cpp。
QColor mix(const QColor &from, const QColor &to, int weight)
{
    const auto channel = [weight](int a, int b)
    {
        return (a * (100 - weight) + b * weight + 50) / 100;
    };
    return QColor(channel(from.red(), to.red()), channel(from.green(), to.green()),
                  channel(from.blue(), to.blue()));
}

double luminance(const QColor &color)
{
    const auto linear = [](int channel)
    {
        const double c = channel / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.red()) + 0.7152 * linear(color.green()) + 0.0722 * linear(color.blue());
}

QColor readableColor(const QColor &original, const QColor &background)
{
    // 同一颜色用作链接、焦点和选中框。只调整显示副本，保持用户保存的原色。
    const auto base = luminance(background) + 0.05;
    const QColor end = base > 0.23 ? Qt::black : Qt::white;
    for (int amount = 0; amount < 100; amount += 4)
    {
        const auto adjusted = mix(original, end, amount);
        const auto value = luminance(adjusted) + 0.05;
        if (value >= base * 4.5 || base >= value * 4.5)
        {
            return adjusted;
        }
    }
    return end;
}

QPalette themePalette(bool dark, const QColor &accent)
{
    const QColor surface(dark ? "#10141c" : "#f5f8fc");
    const QColor base(dark ? "#19212f" : "#ffffff");
    const QColor text(dark ? "#e1ebfa" : "#203652");
    const QColor tint = mix(base, accent, dark ? 16 : 9);
    // 极浅或极深的强调色会让选中背景比普通背景更亮或更暗，按对比度最小的一项校正。
    const auto lessContrast = [dark](const QColor &a, const QColor &b)
    {
        return dark ? luminance(a) > luminance(b) : luminance(a) < luminance(b);
    };
    const auto background = std::min(std::min(surface, base, lessContrast), tint, lessContrast);
    const auto adjusted = readableColor(accent, background);
    const auto muted = readableColor(QColor(dark ? "#a6b9d1" : "#607894"), background);
    const QColor highlighted = dark ? Qt::black : Qt::white;
    auto palette = qApp->style()->standardPalette();
    palette.setColor(QPalette::Window, surface);
    palette.setColor(QPalette::Base, base);
    palette.setColor(QPalette::AlternateBase, tint);
    palette.setColor(QPalette::Button, base);
    palette.setColor(QPalette::Mid, QColor(dark ? "#394a63" : "#dce5f0"));
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::PlaceholderText, muted);
    palette.setColor(QPalette::ToolTipBase, base);
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::Link, adjusted);
    palette.setColor(QPalette::Accent, adjusted);
    palette.setColor(QPalette::Highlight, adjusted);
    palette.setColor(QPalette::HighlightedText, highlighted);
    palette.setColor(QPalette::Midlight, palette.mid().color());
    palette.setColor(QPalette::Disabled, QPalette::Text, muted);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, muted);
    return palette;
}

QPixmap glyphImage(const QString &name, const QColor &color)
{
    const QString source = QString(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
        <path fill="none" stroke="%1" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" d="%2"/>
        </svg>)").arg(color.name(), paths.value(name));
    QSvgRenderer svg(source.toUtf8());
    return render(svg, QSize(24, 24));
}

QIcon glyph(const QString &name, const QString &role = QString())
{
    const auto palette = qApp->palette();
    const bool primary = role == "primary";
    QIcon icon(glyphImage(name, primary ? palette.highlightedText().color() : palette.placeholderText().color()));
    if (role == "nav")
    {
        icon.addPixmap(glyphImage(name, palette.highlight().color()), QIcon::Normal, QIcon::On);
    }
    if (primary)
    {
        icon.addPixmap(glyphImage(name, palette.placeholderText().color()), QIcon::Disabled);
    }
    return icon;
}
}

namespace Style
{
QPixmap picture(const QString &resource, int width)
{
    QSvgRenderer svg(resource);
    const auto size = svg.defaultSize();
    return render(svg, size.scaled(width, width, Qt::KeepAspectRatio));
}

void refreshIcon(QPushButton &button)
{
    const auto name = button.property("glyph").toString();
    if (name.isEmpty())
    {
        return;
    }
    const auto role = button.property("role").toString();
    const int size = qMax(14, qRound(qApp->font().pixelSize() * 1.3));
    button.setIconSize(QSize(size, size));
    button.setIcon(glyph(name, role));
}

void setupSearch(QLineEdit &field, const QString &prompt)
{
    field.setPlaceholderText(prompt);
    field.setAccessibleName(prompt);
    field.setClearButtonEnabled(true);
    auto *icon = field.addAction(glyph("search"), QLineEdit::LeadingPosition);
    icon->setObjectName("searchGlyph");
    icon->setText("搜索");
    QObject::connect(icon, &QAction::triggered, &field, [&field]()
    {
        field.setFocus();
    });
}

void applyTheme(bool dark, const QString &density, int scale, const QString &pageSheet,
    const QColor &accentColor, bool animations)
{
    const int row = density == "compact" ? 30 : density == "relaxed" ? 42 : 36;
    const auto px = [&](int size)
    {
        return qRound(size * scale / 100.0);
    };
    configureControls(scale, row);
    Motion::configure(animations);
    const auto palette = themePalette(dark, accentColor.isValid() ? accentColor : QColor(dark ? "#69b5ff" : "#368ceb"));
    QApplication::setPalette(palette);

    QFont font;
    font.setFamilies(QStringList() << "Microsoft YaHei UI" << "Segoe UI");
    font.setPixelSize(px(14));
    QApplication::setFont(font);

    auto css = sheet(":/components/controls.qss");
    if (!pageSheet.isEmpty())
    {
        css += '\n' + sheet(pageSheet);
    }
    const auto accent = palette.highlight().color();
    const QColor danger(dark ? "#ff9197" : "#bd3040");
    css.replace("@danger", danger.name())
        .replace("@warning", mix(palette.base().color(), danger, 9).name())
        .replace("@success", dark ? "#77dab2" : "#14734d")
        .replace("@accent", accent.name())
        .replace("@hover", mix(accent, dark ? Qt::white : Qt::black, 15).name())
        .replace("@onAccent", palette.highlightedText().color().name())
        .replace("@background", palette.window().color().name())
        .replace("@chrome", mix(palette.base().color(), palette.window().color(), 50).name())
        .replace("@panel", palette.base().color().name())
        .replace("@line", palette.mid().color().name())
        .replace("@text", palette.text().color().name())
        .replace("@secondary", palette.placeholderText().color().name())
        .replace("@handle", dark ? "#415575" : "#cdd9e8")
        .replace("@selected", palette.alternateBase().color().name())
        .replace("@row", QString::number(px(row - 2)))
        .replace("@segment", QString::number(px(row - 10)))
        .replace("@metric", QString::number(px(25)))
        .replace("@cardTitle", QString::number(px(16)))
        .replace("@body", QString::number(px(14)))
        .replace("@small", QString::number(px(13))).replace("@heading", QString::number(px(18)))
        .replace("@title", QString::number(px(22)));
    if (qApp->styleSheet() != css)
    {
        qApp->setStyleSheet(css);
    }

    // 主题预览也要刷新已打开的对话框，不能假设所有控件都属于同一主窗口。
    for (auto *widget : QApplication::allWidgets())
    {
        if (auto *button = qobject_cast<QPushButton *>(widget))
        {
            refreshIcon(*button);
        }
        else if (auto *field = qobject_cast<QLineEdit *>(widget))
        {
            if (auto *icon = field->findChild<QAction *>("searchGlyph", Qt::FindDirectChildrenOnly))
            {
                icon->setIcon(glyph("search"));
            }
        }
    }
}
}
