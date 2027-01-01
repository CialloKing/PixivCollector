#include "Theme.h"
#include "Widgets.h"

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QSvgRenderer>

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

QIcon glyph(const QString &name, bool solid = false)
{
    const auto color = qApp->palette().color(solid ? QPalette::HighlightedText : QPalette::PlaceholderText);
    const QString source = QString(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
        <path fill="none" stroke="%1" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" d="%2"/>
        </svg>)").arg(color.name(), paths.value(name));
    QSvgRenderer svg(source.toUtf8());
    return QIcon(render(svg, QSize(24, 24)));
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
    button.setIcon(glyph(name, role == "primary" || role == "danger"));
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

void applyTheme(bool dark, const QString &density, int scale, const QString &pageSheet)
{
    const int row = density == "compact" ? 30 : density == "relaxed" ? 42 : 36;
    const auto px = [&](int size)
    {
        return qRound(size * scale / 100.0);
    };
    const QString background = dark ? "#18191c" : "#f5f6f8";
    const QString panel = dark ? "#212328" : "#ffffff";
    const QString text = dark ? "#edf1fa" : "#202738";
    const QString secondary = dark ? "#a3acbe" : "#606b80";
    const QString line = dark ? "#343842" : "#e2e6ee";
    const QString selected = dark ? "#263e62" : "#e9f1ff";
    const QString accent = dark ? "#88b5ff" : "#235fcf";

    QPalette palette;
    palette.setColor(QPalette::Window, QColor(background));
    palette.setColor(QPalette::Base, QColor(panel));
    palette.setColor(QPalette::Midlight, QColor(line));
    palette.setColor(QPalette::Button, QColor(panel));
    palette.setColor(QPalette::WindowText, QColor(text));
    palette.setColor(QPalette::ButtonText, QColor(text));
    palette.setColor(QPalette::Text, QColor(text));
    palette.setColor(QPalette::Highlight, QColor("#2463d6"));
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::PlaceholderText, QColor(secondary));
    palette.setColor(QPalette::AlternateBase, QColor(dark ? "#272a31" : "#f8faff"));
    palette.setColor(QPalette::Link, QColor(accent));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor(secondary));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(secondary));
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
    css.replace("@danger", dark ? "#ffaba8" : "#b52b34")
        .replace("@success", dark ? "#77dab2" : "#14734d")
        .replace("@brand", palette.highlight().color().name());
    css.replace("@background", background).replace("@panel", panel).replace("@line", line)
        .replace("@text", text).replace("@secondary", secondary).replace("@selected", selected)
        .replace("@accent", accent).replace("@row", QString::number(px(row)))
        .replace("@body", QString::number(px(14)))
        .replace("@small", QString::number(px(12))).replace("@heading", QString::number(px(18)))
        .replace("@title", QString::number(px(22)));
    qApp->setStyleSheet(css);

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
