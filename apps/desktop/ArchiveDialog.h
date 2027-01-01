#pragma once

#include "library/Library.h"
#include "library/Scan.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QTimer>

class QLabel;
class QListWidget;
class QPushButton;

class ArchiveDialog final : public QDialog
{
    Q_OBJECT

public:
    ArchiveDialog(Library &library, QWidget *parent);
    ~ArchiveDialog() override;
    void manage();
    void add(bool makeDefault);
    void pause();
    bool busy() const;

signals:
    void indexChanged();
    void progress(const QString &message, bool running);

private:
    void refresh(qint64 select = 0);
    void updateActions();
    void run(qint64 id, bool full);
    void report(const QString &message);
    void changeRoot(bool locate);

    Library &library_;
    QList<Root> roots_;
    QListWidget *list_;
    QLabel *message_;
    QPushButton *add_;
    QPushButton *scan_;
    QPushButton *full_;
    QPushButton *default_;
    QPushButton *locate_;
    QPushButton *pause_;
    QTimer timer_;
    QFutureWatcher<ScanResult> watcher_;
    ScanControl control_;
    qint64 active_ = 0;
};
