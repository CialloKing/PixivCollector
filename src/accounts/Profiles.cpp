#include "Profiles.h"
#include "Accounts.h"
#include "library/Recognition.h"

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <qt_windows.h>
#include <dpapi.h>

namespace
{
// 两种登录共享一个原子替换的绑定文件。覆盖后不能再用旧方式恢复同一账号。
QByteArray binding(const Account &account)
{
    return ("pixiv/" + account.profile + "/" + account.uid).toUtf8();
}

QByteArray transform(QByteArray bytes, bool protect)
{
    DATA_BLOB input;
    input.cbData = DWORD(bytes.size());
    input.pbData = reinterpret_cast<BYTE *>(bytes.data());
    DATA_BLOB output = DATA_BLOB();
    const bool ok = protect
        ? CryptProtectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)
        : CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
    if (!ok)
    {
        return QByteArray();
    }
    QByteArray result(reinterpret_cast<char *>(output.pbData), output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return result;
}
}

bool OAuthGrant::valid(bool requireRefresh) const
{
    static const QRegularExpression identifier(R"(\A[A-Za-z0-9._~-]{1,256}\z)");
    static const QRegularExpression value(R"(\A[!-~]{1,4096}\z)");
    return identifier.match(clientId).hasMatch() && (!requireRefresh || value.match(refreshToken).hasMatch())
        && (clientSecret.isEmpty() || (clientId != androidId && value.match(clientSecret).hasMatch()));
}

Profiles::Profiles() : Profiles(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
{
}

Profiles::Profiles(const QString &directory)
{
    if (QDir::isAbsolutePath(directory))
    {
        root_ = QDir(directory).filePath("PixivAccounts");
    }
}

QString Profiles::folder(const QString &profile) const
{
    // 便携库可能来自另一台电脑，禁止其中的字段变成任意磁盘路径。
    static const QRegularExpression id(R"(\A[a-f0-9]{32}\z)");
    if (root_.isEmpty() || !id.match(profile).hasMatch())
    {
        return QString();
    }
    const auto path = QDir(root_).filePath(profile);
    const QStringList folders = QStringList() << root_ << path;
    for (const auto &dir : folders)
    {
        const QFileInfo info(dir);
        if (info.isSymLink() || info.isJunction() || (info.exists() && !info.isDir()))
        {
            return QString();
        }
    }
    return path;
}

QByteArray Profiles::load(const Account &account) const
{
    const auto path = folder(account.profile);
    QFile file(path + ".binding");
    if (path.isEmpty() || !validPid(account.uid) || QFileInfo(file).isSymLink()
        || !file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > 32768)
    {
        return QByteArray();
    }
    return transform(file.read(32768), false);
}

bool Profiles::save(const Account &account, const QByteArray &bytes) const
{
    const auto path = folder(account.profile);
    if (path.isEmpty() || !validPid(account.uid) || !QDir().mkpath(root_) || QFileInfo(path + ".binding").isSymLink())
    {
        return false;
    }
    const auto data = transform(bytes, true);
    QSaveFile file(path + ".binding");
    return !data.isEmpty() && file.open(QIODevice::WriteOnly)
        && file.write(data) == data.size() && file.commit();
}

bool Profiles::remembered(const Account &account) const
{
    return load(account) == binding(account) && QDir(folder(account.profile)).exists();
}

bool Profiles::remember(const Account &account) const
{
    const auto path = folder(account.profile);
    return !path.isEmpty() && QDir(path).exists() && save(account, binding(account));
}

OAuthGrant Profiles::grant(const Account &account) const
{
    const auto data = QJsonDocument::fromJson(load(account)).object();
    OAuthGrant result;
    if (data.value("binding").toString() == QString::fromUtf8(binding(account)))
    {
        result.clientId = data.value("client_id").toString();
        result.refreshToken = data.value("refresh_token").toString();
        result.clientSecret = data.value("client_secret").toString();
    }
    return result.valid() ? result : OAuthGrant();
}

bool Profiles::remember(const Account &account, const OAuthGrant &grant) const
{
    QJsonObject data;
    data.insert("binding", QString::fromUtf8(binding(account)));
    data.insert("client_id", grant.clientId);
    data.insert("refresh_token", grant.refreshToken);
    data.insert("client_secret", grant.clientSecret);
    return grant.valid() && save(account, QJsonDocument(data).toJson(QJsonDocument::Compact));
}

bool Profiles::forget(const QString &profile) const
{
    const auto path = folder(profile);
    const auto file = path + ".binding";
    return !path.isEmpty() && (!QFileInfo::exists(file) || QFile::remove(file));
}
