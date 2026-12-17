#include "file_identity.h"

#include <QDir>
#include <QFile>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace FileIdentity
{
#ifdef Q_OS_WIN
namespace
{
bool identify(const QString &path, BY_HANDLE_FILE_INFORMATION &information)
{
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    const HANDLE handle = ::CreateFileW(
        native.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);

    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }

    const bool ok = ::GetFileInformationByHandle(handle, &information) != FALSE;
    ::CloseHandle(handle);
    return ok;
}
} // namespace

bool sameFile(const QString &first, const QString &second)
{
    BY_HANDLE_FILE_INFORMATION a {};
    BY_HANDLE_FILE_INFORMATION b {};
    return identify(first, a) && identify(second, b) && a.dwVolumeSerialNumber == b.dwVolumeSerialNumber
        && a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
}
#else
bool sameFile(const QString &first, const QString &second)
{
    struct stat a {};
    struct stat b {};
    return ::lstat(QFile::encodeName(first).constData(), &a) == 0 && ::lstat(QFile::encodeName(second).constData(), &b) == 0
        && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}
#endif
} // namespace FileIdentity
