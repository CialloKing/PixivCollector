#include "Review.h"
#include "CompareView.h"
#include "Style.h"
#include "library/Similarity.h"

#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace
{
struct Side
{
    QList<Copy> group;
    int index = -1;

    bool read(Database &db, qint64 content)
    {
        group = copies(db, content);
        for (int i = 0; i < group.size(); ++i)
        {
            if (group.at(i).activeCount() && group.at(i).file.available())
            {
                index = i;
                return true;
            }
        }
        return false;
    }

    const Copy &copy() const
    {
        return group.at(index);
    }

    void describe(QLabel *label, const QString &name) const
    {
        const auto &item = copy();
        const auto &file = item.file;
        const auto &ref = item.refs.first();
        const auto extra = item.activeCount() > 1 ? QString("  另有 %1 条引用").arg(item.activeCount() - 1) : QString();
        label->setText(name + "    " + Review::describe(ref) + extra + "\n"
            + QString("%1 × %2   ·   %3   ·   %4   ·   %5").arg(file.size.width()).arg(file.size.height())
            .arg(item.format.toUpper(), QLocale().formattedDataSize(file.bytes),
                ref.source.isEmpty() ? "本地导入" : "Pixiv / " + ref.source));
        label->setToolTip(QDir::toNativeSeparators(file.path()));
    }
};
}

void Review::similar(QWidget *parent, Library &library)
{
    QDialog dialog(parent);
    dialog.setObjectName("similar");
    dialog.setWindowTitle("相似图片审核");
    dialog.resize(1060, 710);
    auto *column = new QVBoxLayout(&dialog);
    column->setContentsMargins(18, 16, 18, 16);
    column->setSpacing(10);
    auto *top = new QHBoxLayout;
    column->addLayout(top);
    auto *title = Style::label("正在建立相似图索引…", Style::Text::Heading);
    top->addWidget(title, 1);
    auto *mode = new QComboBox;
    mode->setObjectName("compareMode");
    mode->addItems(QStringList() << "并排" << "叠加 50%" << "差异");
    top->addWidget(mode);
    auto *view = new CompareView;
    QObject::connect(mode, &QComboBox::currentIndexChanged, view, &CompareView::setMode);
    Style::action(top, "缩小", [view]()
    {
        view->zoomBy(0.8);
    });
    auto *zoom = Style::action(top, "100%", [view]()
    {
        view->zoomBy(0);
    });
    QObject::connect(view, &CompareView::zoomChanged, zoom, [zoom](int value)
    {
        zoom->setText(QString::number(value) + "%");
    });
    Style::action(top, "放大", [view]()
    {
        view->zoomBy(1.25);
    });
    auto *evidence = Style::label("", Style::Text::Muted);
    column->addWidget(evidence);
    auto *info = new QHBoxLayout;
    auto *a = Style::label("");
    auto *b = Style::label("");
    const auto labels = QList<QLabel *>() << a << b;
    for (auto *label : labels)
    {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        info->addWidget(label, 1);
    }
    column->addLayout(info);
    column->addWidget(view, 1);
    auto *note = Style::label("滚轮同步缩放，拖动平移。保留一侧会预览另一侧的处理范围，文件不会自动删除。", Style::Text::Note);
    note->setWordWrap(true);
    column->addWidget(note);
    auto *row = new QHBoxLayout;
    column->addLayout(row);
    auto *buttons = new QWidget;
    auto *choices = new QHBoxLayout(buttons);
    choices->setContentsMargins(0, 0, 0, 0);
    buttons->setEnabled(false);
    row->addWidget(buttons);
    row->addStretch();
    auto *next = new QPushButton("下一组");
    row->addWidget(next);
    next->setEnabled(false);

    auto &db = library.database();
    ScanControl control;
    QFutureWatcher<SimilarityResult> job;
    QTimer progress;
    SimilarityResult result;
    Side left, right;
    int position = 0;
    const auto show = [&]()
    {
        buttons->setEnabled(false);
        while (!result.pairs.isEmpty())
        {
            position %= int(result.pairs.size());
            const auto &pair = result.pairs.at(position);
            if (left.read(db, pair.a) && right.read(db, pair.b))
            {
                title->setText(QString("相似候选    %1 / %2").arg(position + 1).arg(result.pairs.size()));
                evidence->setText(QString("%1   ·   汉明距离 %2 / 63   ·   候选阈值 ≤ %3   ·   数值越小越相似")
                    .arg(Perceptual::algorithm).arg(pair.distance).arg(Perceptual::threshold));
                left.describe(a, "A");
                right.describe(b, "B");
                view->showPair(left.copy().file, right.copy().file);
                next->setEnabled(result.pairs.size() > 1);
                return;
            }
            result.pairs.removeAt(position);
        }
        title->setText(result.limited ? "本批已审完，刷新继续" : "暂无待审核的相似图片");
        next->setEnabled(false);
        evidence->setText("已保留、已忽略的内容对将跳过。内容变化后可重新评估。");
        a->clear();
        b->clear();
        view->showPair(Location(), Location());
    };
    QObject::connect(view, &CompareView::ready, buttons, [&, buttons](bool ready)
    {
        buttons->setEnabled(ready && !result.pairs.isEmpty() && !job.isRunning());
    });
    const auto decide = [&](const QString &choice)
    {
        const auto pair = result.pairs.at(position);
        if (!verified(left.copy().file) || !verified(right.copy().file))
        {
            throw std::runtime_error("文件在审核期间发生变化，请重新扫描。");
        }
        if (choice == "保留 A" || choice == "保留 B")
        {
            const auto &discard = choice == "保留 A" ? right : left;
            const auto &keep = choice == "保留 A" ? left : right;
            auto plan = planCopy(discard.group, CopyAction::Trash, discard.index, 0);
            plan.preserve = keep.copy();
            if (!confirm(&dialog, db, plan))
            {
                return;
            }
        }
        rememberPair(db, pair, choice);
        result.pairs.removeAt(position);
        show();
    };
    const QStringList options = QStringList() << "保留 A" << "保留 B" << "全部保留" << "忽略此组";
    for (const auto &choice : options)
    {
        Style::action(choices, choice, [&, choice]()
        {
            decide(choice);
        });
    }
    QObject::connect(next, &QPushButton::clicked, &dialog, [&]()
    {
        ++position;
        try
        {
            show();
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(&dialog, "读取失败", QString::fromUtf8(e.what()));
        }
    });
    QObject::connect(&progress, &QTimer::timeout, &dialog, [&]()
    {
        evidence->setText(QString("已检查 %1 份内容   ·   复用 %2 个指纹   ·   关闭窗口可停止").arg(control.processed.load())
            .arg(control.skipped.load()));
    });
    const auto refresh = [&]()
    {
        if (job.isRunning())
        {
            return;
        }
        title->setText("正在检索相似图片…");
        position = 0;
        control.processed = control.skipped = 0;
        result = SimilarityResult();
        buttons->setEnabled(false);
        next->setEnabled(false);
        progress.start(250);
        job.setFuture(QtConcurrent::run([path = library.databasePath(), &control]()
        {
            return findSimilar(path, control);
        }));
    };
    auto *reload = Style::action(row, "刷新", refresh);
    QObject::connect(&job, &QFutureWatcherBase::started, reload, [reload]()
    {
        reload->setEnabled(false);
    });
    QObject::connect(&job, &QFutureWatcherBase::finished, &dialog, [&]()
    {
        progress.stop();
        reload->setEnabled(true);
        try
        {
            result = job.result();
            note->setText(QString("新检查 %1 份，复用 %2 份，跳过无结构或不可读 %3 份。%4滚轮缩放，拖动平移。保留一侧需另行确认。")
                .arg(control.processed.load()).arg(control.skipped.load()).arg(result.unavailable)
                .arg(result.limited ? "每批最多 1000 对。" : ""));
            show();
        }
        catch (const std::exception &e)
        {
            title->setText("无法完成相似图检索");
            evidence->setText(QString::fromUtf8(e.what()));
        }
    });
    Style::action(row, "关闭", [&]()
    {
        dialog.reject();
    });
    refresh();
    dialog.exec();
    control.pause = true;
    job.waitForFinished();
}
