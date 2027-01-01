#include "Profiles.h"
#include "Accounts.h"
#include "library/Recognition.h"

#include <QDir>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <qt_windows.h>
#include <dpapi.h>

namespace
{
// WebView2 负责网页会话。应用只保护本用户同意在下次启动时复查的身份与目录绑定。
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
    LocalFree(output.pbData);
    return result;
}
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

bool Profiles::remembered(const Account &account) const
{
    const auto path = folder(account.profile);
    QFile file(path + ".binding");
    return !path.isEmpty() && validPid(account.uid) && QDir(path).exists()
        && file.open(QIODevice::ReadOnly) && file.size() > 0 && file.size() <= 4096
        && transform(file.read(4096), false) == binding(account);
}

bool Profiles::remember(const Account &account) const
{
    const auto path = folder(account.profile);
    if (path.isEmpty() || !validPid(account.uid) || !QDir(path).exists())
    {
        return false;
    }
    const auto data = transform(binding(account), true);
    QSaveFile file(path + ".binding");
    return !data.isEmpty() && file.open(QIODevice::WriteOnly)
        && file.write(data) == data.size() && file.commit();
}

bool Profiles::forget(const QString &profile) const
{
    const auto path = folder(profile);
    const auto file = path + ".binding";
    return !path.isEmpty() && (!QFileInfo::exists(file) || QFile::remove(file));
}
