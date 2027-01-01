#include "Review.h"
#include "Style.h"
#include "providers/Booru.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace
{
// 两站均不使用浏览器 Cookie，文件请求也不转发检索凭据或跟随重定向。
void fetch(QNetworkAccessManager &network, QNetworkRequest request, int limit,
    std::function<void(int, const QByteArray &)> done)
{
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setTransferTimeout(30000);
    auto *reply = network.get(request);
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply, limit]()
    {
        if (reply->bytesAvailable() > limit)
        {
            reply->abort();
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, &network, [reply, done, limit]()
    {
        reply->deleteLater();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 200 && (reply->error() != QNetworkReply::NoError || reply->bytesAvailable() > limit))
        {
            done(0, QByteArray());
            return;
        }
        done(status, reply->readAll());
    });
}
}

void Review::backups(QWidget *parent, Library &library, const QStringList &ids)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("第三方候选与已保存版本");
    dialog.resize(1030, 640);
    auto *layout = new QVBoxLayout(&dialog);
    auto *sites = new QHBoxLayout;
    layout->addLayout(sites);
    auto *site = new QComboBox;
    site->addItems(QStringList() << "Danbooru" << "Gelbooru");
    sites->addWidget(site);
    auto *user = new QLineEdit;
    auto *key = new QLineEdit;
    key->setEchoMode(QLineEdit::Password);
    key->setPlaceholderText("本站 API Key · 仅本窗口有效");
    sites->addWidget(user);
    sites->addWidget(key);
    auto *preview = Style::label("", Style::Text::Note);
    preview->setTextFormat(Qt::PlainText);
    preview->setWordWrap(true);
    preview->setMaximumHeight(74);
    layout->addWidget(preview);
    auto *list = new QTreeWidget;
    list->setRootIsDecorated(false);
    list->setHeaderLabels(QStringList() << "PID" << "来源" << "帖子" << "尺寸" << "页号" << "证据 / 结果" << "原链接");
    list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    layout->addWidget(list, 1);
    auto *note = Style::label("未发送请求。仅在有权访问所选来源时查询。", Style::Text::Note);
    note->setTextFormat(Qt::PlainText);
    note->setWordWrap(true);
    note->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(note);
    auto *actions = new QHBoxLayout;
    layout->addLayout(actions);
    auto *page = new QSpinBox;
    page->setRange(-1, 9999);
    page->setSpecialValueText("待核实");
    page->setValue(-1);
    page->setPrefix("p");
    auto *preferred = new QCheckBox("首选展示");
    actions->addWidget(new QLabel("关联页号（从 0 开始）"));
    actions->addWidget(page);
    actions->addWidget(preferred);
    actions->addStretch();
    auto *saved = new QComboBox;
    saved->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto *local = new QHBoxLayout;
    layout->addLayout(local);
    local->addWidget(new QLabel("已存备份"));
    local->addWidget(saved, 1);
    QList<Media> media;
    const auto reload = [&]()
    {
        saved->clear();
        media.clear();
        for (const auto &m : versions(library.database()))
        {
            if (m.kind == "backup" && ids.contains(m.pid))
            {
                media.append(m);
                saved->addItem(m.pid + " · " + m.label());
                saved->setItemData(saved->count() - 1, m.file.evidence + "\n" + m.file.hash, Qt::ToolTipRole);
            }
        }
    };
    reload();
    Style::action(local, "定位", [&]()
    {
        if (saved->currentIndex() >= 0)
        {
            Style::locate(&dialog, media.at(saved->currentIndex()).file);
        }
    });
    Style::action(local, "切换首选 / 恢复原图", [&]()
    {
        if (saved->currentIndex() >= 0)
        {
            auto item = media.at(saved->currentIndex());
            if (item.preferred)
            {
                item.id = 0;
            }
            Transaction tx(library.database());
            preferMedia(library.database(), item);
            updateManifest(library.database(), item.work);
            tx.commit();
            reload();
        }
    });
    const auto update = [&]()
    {
        key->clear();
        user->clear();
        const bool dan = !site->currentIndex();
        user->setPlaceholderText(dan ? "Danbooru 用户名（可选）" : "Gelbooru 用户 ID（可选）");
        const auto text = site->currentText() + (dan ? " · pixiv:PID" : " · source:https://www.pixiv.net/artworks/PID")
            + QString(" · 每个 PID 前 50 条 · 共 %1 个，只发送以下编号与本站认证信息\n").arg(ids.size()) + ids.join("、");
        preview->setText(text);
        preview->setToolTip(text);
    };
    update();
    QObject::connect(site, &QComboBox::currentIndexChanged, &dialog, update);
    QList<Booru::Candidate> candidates;
    const auto current = [&]()
    {
        return list->currentItem() ? list->currentItem()->data(0, Qt::UserRole).toInt() - 1 : -1;
    };
    QObject::connect(list, &QTreeWidget::currentItemChanged, &dialog, [&]()
    {
        const auto item = candidates.value(current());
        page->setValue(item.page);
        page->setEnabled(item.page < 0);
        if (!item.post.isEmpty())
        {
            note->setText(item.evidence + " · " + item.source
                + (item.file.isEmpty() ? " · 未提供可用下载地址" : " · 文件域名 " + item.file.host()));
        }
    });
    QNetworkAccessManager network;
    QList<QNetworkRequest> pending;
    QTimer timer;
    timer.setSingleShot(true);
    const auto busy = [&](bool value)
    {
        const QList<QHBoxLayout *> rows =
        {
            sites, actions
        };
        for (auto *row : rows)
        {
            for (int i = 0; i < row->count(); ++i)
            {
                if (auto *widget = row->itemAt(i)->widget())
                {
                    widget->setEnabled(!value);
                }
            }
        }
        list->setEnabled(!value);
        page->setEnabled(!value && candidates.value(current()).page < 0);
    };
    QObject::connect(&timer, &QTimer::timeout, &dialog, [&]()
    {
        const auto pid = ids.at(ids.size() - pending.size());
        const auto name = site->currentText();
        note->setText("正在查询 " + name + " · PID " + pid);
        fetch(network, pending.takeFirst(), 8 << 20, [&, pid, name](int status, const QByteArray &data)
        {
            const auto result = Booru::parse(name, pid, status, data);
            if (result.items.isEmpty())
            {
                new QTreeWidgetItem(list, QStringList() << pid << name << "" << "" << "" << result.status);
            }
            for (const auto &c : result.items)
            {
                auto *row = new QTreeWidgetItem(list, QStringList() << pid << name << c.post
                    << (c.size.isEmpty() ? "未知" : QString("%1 × %2").arg(c.size.width()).arg(c.size.height()))
                    << (c.page < 0 ? "未知" : QString::number(c.page)) << c.evidence << c.source);
                candidates.append(c);
                row->setData(0, Qt::UserRole, candidates.size());
            }
            if (!pending.isEmpty() && (!result.items.isEmpty() || result.status == "无结果"))
            {
                timer.start(1100);
                return;
            }
            note->setText(result.status + (pending.isEmpty() ? " · 查询结束" : " · 已停止后续查询"));
            pending.clear();
            busy(false);
        });
    });
    Style::action(sites, "确认查询", [&]()
    {
        QMessageBox confirm(QMessageBox::Question, "核对外发范围", "我有权使用本站接口查询下列作品。\n"
            + preview->text().section('\n', 0, 0) + "\n" + ids.mid(0, 10).join("、")
            + (ids.size() > 10 ? " …（展开详情查看全部）" : ""), QMessageBox::Yes | QMessageBox::Cancel, &dialog);
        confirm.setDetailedText(preview->text());
        confirm.setDefaultButton(QMessageBox::Cancel);
        if (confirm.exec() != QMessageBox::Yes)
        {
            return;
        }
        pending.clear();
        for (const auto &pid : ids)
        {
            pending << Booru::search(site->currentText(), pid, user->text().trimmed(), key->text());
        }
        // 刷新一站时保留另一站的结果，方便横向核实来源与页码。
        for (int i = list->topLevelItemCount() - 1; i >= 0; --i)
        {
            if (list->topLevelItem(i)->text(1) == site->currentText())
            {
                delete list->takeTopLevelItem(i);
            }
        }
        busy(true);
        timer.start(0);
    });
    Style::action(actions, "拒绝候选", [&]()
    {
        if (current() >= 0)
        {
            delete list->currentItem();
        }
    });
    Style::action(actions, "确认保存备份", [&]()
    {
        const auto c = candidates.value(current());
        const auto index = page->value();
        if (c.file.isEmpty() || index < 0)
        {
            throw std::invalid_argument("请选择有文件地址的候选并核实页号。");
        }
        const auto path = writableRoot(library).path;
        if (QMessageBox::question(&dialog, "确认保存权限与关联",
            QString("确认有权保存 %1 帖子 %2 的文件，关联至 PID %3 p%4？\n独立副本保存在 %5")
                .arg(c.site, c.post, c.pid).arg(index).arg(path),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        {
            return;
        }
        busy(true);
        note->setText("正在获取并核实文件…");
        fetch(network, QNetworkRequest(c.file), 128 << 20, [&, c, index](int status, const QByteArray &data)
        {
            busy(false);
            try
            {
                if (status == 200)
                {
                    note->setText("已保存 · " + Booru::accept(library, c, index, preferred->isChecked(), data));
                    reload();
                }
                else
                {
                    note->setText("未保存 · " + Booru::parse(c.site, c.pid, status, data).status);
                }
            }
            catch (const std::exception &e)
            {
                note->setText(QString::fromUtf8(e.what()));
            }
        });
    });
    dialog.exec();
}
