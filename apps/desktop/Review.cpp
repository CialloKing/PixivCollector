#include "components/Feedback.h"
#include "Review.h"
#include "Style.h"

#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

QString Review::describe(const Reference &ref)
{
    QString name = ref.pid.isEmpty() ? "本地 #" + QString::number(ref.work) : "PID " + ref.pid;
    name += ref.page < 0 ? " · 页号未知" : QString(" · p%1").arg(ref.page);
    return name;
}

namespace
{
QString effect(const CopyPlan &plan)
{
    switch (plan.action)
    {
    case CopyAction::Link:
        return "用保留文件的同卷硬链接替换所选路径。今后修改其中任一文件都会同时改变其他硬链接。";
    case CopyAction::Unify:
        return "把所选路径的全部有效引用与原图版本指向保留文件。原路径与文件保留，可稍后单独回收。";
    case CopyAction::Restore:
        return "重新关联所选文件和作品页。已有下载排除规则保持不变。";
    case CopyAction::Remove:
        return "只解除所选关联，磁盘文件保留。重复扫描不会自动恢复，可在此重新关联。";
    case CopyAction::BlockWork:
        return "后续任务排除此 PID 的所有页。保留已有文件，可从排除规则中撤销。";
    case CopyAction::BlockArtist:
        return "后续任务排除画师 UID " + plan.ref().artistId + " 的所有作品。保留已有文件，可从排除规则中撤销。";
    case CopyAction::Trash:
    case CopyAction::Ignore:
        return QString(plan.physical ? "移入 Windows 回收站。若无法回收将停止。" :
            "仍有其他作品页在使用此路径。只解除所选关联，保留磁盘文件。")
            + (plan.action == CopyAction::Ignore ? "后续任务会跳过所选页，直到撤销忽略。" : "后续可重新下载。");
    }
    return QString();
}
}

bool Review::confirm(QWidget *parent, Database &db, const CopyPlan &plan)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("核对影响范围");
    dialog.setObjectName("copyPreview");
    dialog.resize(660, 420);
    auto *column = new QVBoxLayout(&dialog);
    column->addWidget(Style::label(actionName(plan.action) + "  ·  " + describe(plan.ref()), Style::Text::Heading));
    auto *note = Style::label(effect(plan), Style::Text::Muted);
    note->setWordWrap(true);
    column->addWidget(note);
    QStringList paths;
    if (plan.preserve)
    {
        paths << "保留的相似图   " + QDir::toNativeSeparators(plan.preserve->file.path()) << "";
    }
    for (int i = 0; i < plan.group.size(); ++i)
    {
        const auto &copy = plan.group.at(i);
        const auto label = i == plan.index ? "所选路径" : i == plan.keep ? "保留文件" : "相同内容";
        paths << label + QString("   ") + QDir::toNativeSeparators(copy.file.path());
        for (const auto &ref : copy.refs)
        {
            paths << QString("    %1   %2   %3").arg(describe(ref), ref.active ? "已关联" : "已移出",
                ref.versions.isEmpty() ? QString() : "原图版本   " + ref.versions);
        }
        paths << "";
    }
    auto *details = new QPlainTextEdit(paths.join('\n'));
    details->setReadOnly(true);
    column->addWidget(details, 1);
    auto *last = new QCheckBox("我确认将最后一份已核实的原图移入回收站");
    last->setObjectName("lastOriginal");
    last->setVisible(plan.last);
    column->addWidget(last);
    auto *row = new QHBoxLayout;
    column->addLayout(row);
    row->addStretch();
    Style::action(row, "取消", [&]()
    {
        dialog.reject();
    })->setDefault(true);
    auto *apply = Style::action(row, plan.physical ? "继续删除…" : "确认执行", [&]()
    {
        dialog.accept();
    }, plan.physical ? Style::Button::Danger : Style::Button::Primary);
    apply->setObjectName("applyCopy");
    apply->setEnabled(!plan.last);
    QObject::connect(last, &QCheckBox::toggled, apply, &QPushButton::setEnabled);
    if (dialog.exec() != QDialog::Accepted)
    {
        return false;
    }
    if (plan.physical && !Style::confirm(parent, "确认移入回收站",
        "移入回收站后请从 Windows 回收站恢复文件。\n\n" + QDir::toNativeSeparators(plan.item().file.path()), QMessageBox::Cancel, Style::Button::Danger))
    {
        return false;
    }
    applyCopy(db, plan, last->isChecked());
    return true;
}
