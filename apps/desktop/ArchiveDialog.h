#pragma once

#include "library/Library.h"
#include "library/Scan.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QTimer>
#include <functional>

class QComboBox;
class QTreeWidget;
class QSpinBox;
class QTabWidget;
struct Inspection;
enum class RootAction;

class QLabel;
class QListWidget;
class QPushButton;

class ArchiveDialog final : public QDialog
{
    Q_OBJECT

public:
    ArchiveDialog(Library &library, QWidget *parent, Settings *settings = nullptr);
    ~ArchiveDialog() override;
    void manage();
    void externalJob(bool running);
    void showInspections();
    void add(bool makeDefault);
    void pause();
    bool busy() const;

signals:
    void indexChanged();
    void rebuildCache();
    void progress(const QString &message, bool running);

private:
    void refresh(qint64 select = 0);
    void updateActions();
    void run(qint64 id, bool full);
    void start(qint64 id, const QString &name, std::function<QString(ScanControl &)> job);
    void inspect(Inspection options);
    void history();
    void showFindings();
    QWidget *inspectionPage();
    void scheduledCheck();
    QWidget *backupPage();
    void storage(Settings &settings);
    void transfer(RootAction action);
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
    QTimer inspectionClock_;
    QLabel *inspectionDue_;
    QFutureWatcher<QString> watcher_;
    QTabWidget *tabs_;
    QComboBox *runs_;
    QTreeWidget *issues_;
    QSpinBox *rate_;
    QWidget *inspectionActions_;
    QWidget *transfers_;
    QString operation_;
    ScanControl control_;
    qint64 active_ = 0;
};
