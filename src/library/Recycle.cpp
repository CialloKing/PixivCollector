#include "Recycle.h"
#include "Content.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QUuid>
#include <qt_windows.h>
#include <shlobj.h>
#include <wrl/client.h>

namespace
{
std::wstring native(const QString &path)
{
    return QDir::toNativeSeparators(path).toStdWString();
}
}

bool discardVerifiedCopy(const Location &source, const Location &target)
{
    // 保持两端句柄直到删除提交，禁止路径在摘要核对与删除之间被替换。
    const auto open = [](const Location &file, DWORD access)
    {
        return CreateFileW(QDir::toNativeSeparators(file.path()).toStdWString().c_str(),
            GENERIC_READ | access, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    };
    const auto from = open(source, DELETE);
    const auto to = open(target, 0);
    const auto release = qScopeGuard([=]()
    {
        if (from != INVALID_HANDLE_VALUE)
        {
            CloseHandle(from);
        }
        if (to != INVALID_HANDLE_VALUE)
        {
            CloseHandle(to);
        }
    });
    if (from == INVALID_HANDLE_VALUE || to == INVALID_HANDLE_VALUE || !source.available() || !target.available())
    {
        return false;
    }
    QByteArray block(512 * 1024, Qt::Uninitialized);
    const HANDLE handles[] =
    {
        from, to
    };
    for (const auto handle : handles)
    {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        DWORD count = 0;
        do
        {
            if (!ReadFile(handle, block.data(), DWORD(block.size()), &count, nullptr))
            {
                return false;
            }
            hash.addData(QByteArrayView(block.constData(), count));
        } while (count);
        if (QString::fromLatin1(hash.result().toHex()) != source.hash)
        {
            return false;
        }
    }
    FILE_DISPOSITION_INFO disposition;
    disposition.DeleteFile = TRUE;
    return SetFileInformationByHandle(from, FileDispositionInfo, &disposition, sizeof(disposition));
}

bool recycleFile(const Location &file)
{
    using Microsoft::WRL::ComPtr;
    const auto init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(init))
    {
        return false;
    }
    const auto release = qScopeGuard([]()
    {
        CoUninitialize();
    });
    ComPtr<IShellItem> source, parent, bin, moved;
    ComPtr<ITransferSource> transfer;
    // 只请求回收，并要求 Shell 返回回收后的条目。失败时不调用普通删除。
    return SUCCEEDED(SHCreateItemFromParsingName(native(file.path()).c_str(), nullptr, IID_PPV_ARGS(&source)))
        && SUCCEEDED(source->GetParent(&parent))
        && SUCCEEDED(parent->BindToHandler(nullptr, BHID_Transfer, IID_PPV_ARGS(&transfer)))
        && SUCCEEDED(SHGetKnownFolderItem(FOLDERID_RecycleBinFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&bin)))
        && file.available()
        && SUCCEEDED(transfer->RecycleItem(source.Get(), bin.Get(), TSF_NORMAL, &moved))
        && moved && !QFileInfo::exists(file.path());
}

QString replaceWithLink(const Location &file, const Location &keep)
{
    if (file.stamp.section(':', 0, 0) != keep.stamp.section(':', 0, 0) || file.stamp == keep.stamp)
    {
        throw std::runtime_error("跨卷或已经是同一文件，无法替换。");
    }
    const auto source = native(file.path());
    const auto target = native(keep.path());
    wchar_t volume[MAX_PATH + 1];
    DWORD flags = 0;
    if (!GetVolumePathNameW(source.c_str(), volume, MAX_PATH + 1)
        || !GetVolumeInformationW(volume, nullptr, 0, nullptr, nullptr, &flags, nullptr, 0)
        || !(flags & FILE_SUPPORTS_HARD_LINKS))
    {
        throw std::runtime_error("无法确认此卷支持硬链接，未改变文件。");
    }
    auto saved = file;
    saved.relative += "." + QUuid::createUuid().toString(QUuid::Id128) + ".bak";
    const auto backup = native(saved.path());
    // 先让出原名。硬链接创建失败时只恢复自己的备份，绝不覆盖新占用这个名字的文件。
    if (!file.available() || !keep.available() || !MoveFileW(source.c_str(), backup.c_str()))
    {
        throw std::runtime_error("文件已改变或被占用，不能替换。");
    }
    const auto path = QString::fromStdWString(backup);
    if (fileStamp(path) != file.stamp || !CreateHardLinkW(source.c_str(), target.c_str(), nullptr))
    {
        if (!MoveFileW(backup.c_str(), source.c_str()))
        {
            throw std::runtime_error(("未能恢复原名，请核对备份 " + path).toStdString());
        }
        throw std::runtime_error("文件已变化或此卷不支持硬链接，已恢复原名。");
    }
    auto linked = file;
    linked.stamp = keep.stamp;
    if (!keep.available() || !discardVerifiedCopy(saved, linked))
    {
        throw std::runtime_error(("硬链接未完成复核或清理，已保留备份 " + path).toStdString());
    }
    return linked.stamp;
}
