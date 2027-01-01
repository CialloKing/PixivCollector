#include "components/Layouts.h"
#include "MainWindow.h"
#include "Style.h"
#include "Keys.h"
#include "AccountDialog.h"

#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QFileDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScopedValueRollback>

void MainWindow::openSettings()
{
    QDialog dialog(this);
    dialog.setWindowTitle("设置");
    dialog.resize(620, 526);
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto *body = new QWidget;
    scroll->setWidget(body);
    layout->addWidget(scroll);
    auto *column = new QVBoxLayout(body);
    column->setContentsMargins(24, 20, 24, 8);
    column->setSpacing(14);
    auto *form = new Style::SettingsGroup("外观");
    auto *theme = new QComboBox;
    theme->setObjectName("theme");
    theme->addItem("跟随系统", "system");
    theme->addItem("浅色", "light");
    theme->addItem("深色", "dark");
    auto *density = new QComboBox;
    density->setObjectName("density");
    density->addItem("紧凑", "compact");
    density->addItem("标准", "standard");
    density->addItem("宽松", "relaxed");
    auto *scale = new QComboBox;
    scale->setObjectName("scale");
    for (int i = 80; i <= 150; i += 10)
    {
        scale->addItem(QString::number(i) + "%", i);
    }
    auto *accent = new Style::AccentButton;
    accent->setObjectName("accent");
    accent->setMinimumWidth(184);
    auto *animations = new QCheckBox;
    animations->setObjectName("animations");
    form->add("主题", theme);
    form->add("强调色", accent, "按钮和选中项会自动调整对比度。");
    form->add("界面密度", density);
    form->add("界面缩放", scale);
    form->add("界面动效", animations, "按钮反馈、开关滑动和标签切换。");
    column->addWidget(form);

    auto *actions = new Style::ToolRow;
    auto *load = new QPushButton("导入外观");
    auto *save = new QPushButton("导出外观");
    auto *reset = Style::button("恢复默认外观", QString(), Style::Button::Link);
    auto *keys = new QPushButton("快捷键");
    auto *accounts = new QPushButton("账号");
    connect(accounts, &QPushButton::clicked, accounts_, &AccountDialog::manage);
    auto bindings = bindings_;
    connect(keys, &QPushButton::clicked, &dialog, [&]()
    {
        Keys::edit(&dialog, bindings);
    });
    reset->setObjectName("resetAppearance");
    actions->leading->addWidget(load);
    actions->leading->addWidget(save);
    actions->leading->addStretch();
    actions->trailing->addWidget(reset);
    actions->trailing->addWidget(keys);
    actions->trailing->addWidget(accounts);
    column->addWidget(actions);

    auto *about = Style::label("PixivCollector " + QApplication::applicationVersion()
        + "  ·  独立第三方应用，由项目维护者开发和分发，与 pixiv 官方无隶属关系。", Style::Text::Note);
    about->setWordWrap(true);
    column->addWidget(about);
    column->addStretch();

    auto *buttons = new QHBoxLayout;
    auto *cancel = new QPushButton("取消");
    auto *accept = Style::button("保存", "", Style::Button::Primary);
    accept->setObjectName("saveAppearance");
    accept->setDefault(true);
    buttons->setContentsMargins(24, 6, 24, 18);
    auto *hint = Style::label("取消将还原本次预览。", Style::Text::Note);
    hint->setWordWrap(true);
    buttons->addWidget(hint, 1);
    buttons->addWidget(cancel);
    buttons->addWidget(accept);
    layout->addLayout(buttons);

    const auto previous = appearance_;
    bool imported = false;
    bool selecting = false;
    const auto select = [&](const Appearance &value)
    {
        // 只暂停页面预览，开关自身仍需响应 toggled 以同步滑块位置。
        QScopedValueRollback guard(selecting, true);
        accent->setColor(QColor(value.accent));
        animations->setChecked(value.animations);
        theme->setCurrentIndex(theme->findData(value.theme));
        density->setCurrentIndex(density->findData(value.density));
        scale->setCurrentIndex(scale->findData(value.scale));
    };
    select(previous);
    const auto preview = [&]()
    {
        if (selecting)
        {
            return;
        }
        Appearance value;
        value.animations = animations->isChecked();
        if (accent->color().isValid())
        {
            value.accent = accent->color().name();
        }
        value.theme = theme->currentData().toString();
        value.density = density->currentData().toString();
        value.scale = scale->currentData().toInt();
        applyAppearance(value);
    };
    connect(accent, &Style::AccentButton::colorChanged, &dialog, preview);
    connect(animations, &QCheckBox::toggled, &dialog, preview);
    connect(theme, &QComboBox::currentIndexChanged, &dialog, preview);
    connect(density, &QComboBox::currentIndexChanged, &dialog, preview);
    connect(scale, &QComboBox::currentIndexChanged, &dialog, preview);
    connect(reset, &QPushButton::clicked, &dialog, [&]()
    {
        select(Appearance());
        preview();
    });
    connect(load, &QPushButton::clicked, &dialog, [&]()
    {
        const auto path = QFileDialog::getOpenFileName(&dialog, "导入外观", QString(), "JSON (*.json)");
        if (path.isEmpty())
        {
            return;
        }
        auto value = appearance_;
        const auto error = Settings::importAppearance(path, value);
        if (!error.isEmpty())
        {
            QMessageBox::warning(&dialog, "无法导入外观", error);
            return;
        }
        imported = true;
        select(value);
        preview();
    });
    connect(save, &QPushButton::clicked, &dialog, [&]()
    {
        const auto path = QFileDialog::getSaveFileName(&dialog, "导出外观", "appearance.json", "JSON (*.json)");
        if (!path.isEmpty())
        {
            const auto error = settings_.exportAppearance(path, appearance_);
            if (!error.isEmpty())
            {
                QMessageBox::warning(&dialog, "无法导出外观", error);
            }
        }
    });
    connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(accept, &QPushButton::clicked, &dialog, [&]()
    {
        auto state = layoutState();
        state.insert("keys", bindings);
        const auto error = settings_.save(appearance_, state, imported);
        if (error.isEmpty())
        {
            bindings_ = bindings;
            dialog.accept();
        }
        else
        {
            QMessageBox::warning(&dialog, "无法保存设置", error);
        }
    });
    if (dialog.exec() != QDialog::Accepted)
    {
        applyAppearance(previous);
    }
}
