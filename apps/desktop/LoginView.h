#pragma once

#include <QWidget>
#include <memory>

class LoginView final : public QWidget
{
    Q_OBJECT

public:
    enum Mode
    {
        Login, Restore, Logout
    };

    explicit LoginView(QWidget *parent);
    ~LoginView() override;
    static bool available();
    static bool allowed(const QUrl &url);
    void start(const QString &folder, Mode mode);
    void checkIdentity();
    void discard();

signals:
    void status(const QString &message);
    void identity(const QString &uid, const QString &name);
    void failed(const QString &reason);
    void cleared(bool success);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    struct Browser;
    std::unique_ptr<Browser> browser_;
};
