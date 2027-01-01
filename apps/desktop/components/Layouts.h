#pragma once

#include <QBoxLayout>
#include <QButtonGroup>
#include <QFrame>

class QLabel;

namespace Style
{
class ToolRow final : public QWidget
{
public:
    ToolRow();
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    QHBoxLayout *leading = new QHBoxLayout;
    QHBoxLayout *trailing = new QHBoxLayout;

protected:
    bool event(QEvent *event) override;

private:
    QBoxLayout *row_;
};

class Segments final : public QFrame
{
    Q_OBJECT

public:
    explicit Segments(const QStringList &choices);
    int currentIndex() const;
    void setCurrentIndex(int index);

signals:
    void currentIndexChanged(int index);

private:
    QButtonGroup group_;
};

QVBoxLayout *card(QBoxLayout *parent, const QString &title, QWidget *action = nullptr);
QLabel *metric(QBoxLayout *parent, const QString &name, const QString &value = QString());

class SettingsGroup final : public QFrame
{
public:
    explicit SettingsGroup(const QString &title);
    void add(const QString &name, QWidget *field, const QString &description = QString());
    bool filter(const QString &term);

private:
    QString title_;
    struct Row
    {
        QWidget *container;
        QWidget *divider;
        QWidget *field;
        QString keywords;
    };
    QVBoxLayout *rows_;
    QList<Row> entries_;
};
}
