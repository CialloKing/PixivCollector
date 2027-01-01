#pragma once

#include "library/Library.h"

#include <QScrollArea>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QPlainTextEdit;

class Inspector final : public QScrollArea
{
    Q_OBJECT

public:
    Inspector();
    void display(const Card &card, const QList<Location> &files);
    void enableEditing(bool enabled);

signals:
    void manage(qint64 file, qint64 work, int page);
    void confirm(qint64 file, const QString &pid, int page);

private:
    void select(int row);

    QList<Location> files_;
    qint64 work_ = 0;
    QString pid_;
    QString info_;
    QLabel *summary_;
    QWidget *form_;
    QComboBox *pages_;
    QPlainTextEdit *details_;
    QPushButton *locate_;
    QLineEdit *pidEdit_;
    QLineEdit *pageEdit_;
    QPushButton *apply_;
};
