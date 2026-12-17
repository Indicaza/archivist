// EditFileSystem on Windows, with Win32 calls that keep the POSIX contract:
// exclusive creation, hard links that never replace, renames that replace in
// one step, and names removed without following links. Paths are passed as
// UTF-16 with the \\?\ prefix, so Unicode and long paths behave as on Unix.
#include "edit_file_system.h"

#include <QDir>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <string>

namespace EditFileSystem
{
namespace
{
Code codeFor(DWORD number)
{
    switch (number) {
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return Code::Exists;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
    case ERROR_BAD_NETPATH:
        return Code::NotFound;
    case ERROR_DIRECTORY:
        return Code::NotDirectory;
    case ERROR_CANT_RESOLVE_FILENAME:
        return Code::Loop;
    case ERROR_ACCESS_DENIED:
    case ERROR_WRITE_PROTECT:
        return Code::Access;
    case ERROR_PRIVILEGE_NOT_HELD:
        return Code::Permission;
    case ERROR_DIR_NOT_EMPTY:
        return Code::NotEmpty;
    case ERROR_NOT_SAME_DEVICE:
        return Code::CrossDevice;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
        return Code::NoSpace;
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_USER_MAPPED_FILE:
        return Code::Busy;
    case ERROR_CRC:
    case ERROR_IO_DEVICE:
        return Code::Io;
    default:
        return Code::Other;
    }
}

QString systemMessage(DWORD number)
{
    wchar_t *buffer = nullptr;
    const DWORD length = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, number, 0, reinterpret_cast<wchar_t *>(&buffer), 0, nullptr);
    QString text = length > 0 ? QString::fromWCharArray(buffer, static_cast<qsizetype>(length)).trimmed() : QString();
    ::LocalFree(buffer);

    if (text.endsWith(QLatin1Char('.'))) {
        text.chop(1);
    }

    return text.isEmpty() ? QStringLiteral("unknown error") : text.toLower();
}

[[noreturn]] void fail(DWORD number, const QString &syscall, const QString &path, const QString &destination = {})
{
    const QString detail = QStringLiteral("WIN%1: %2").arg(number).arg(systemMessage(number));
    throw Error(codeFor(number), syscall, path, destination, detail);
}

// UTF-16, backslashes, and \\?\ for absolute paths so no 260-character
// limit or name rewriting applies. Callers always pass clean absolute paths.
std::wstring native(const QString &path)
{
    QString text = QDir::toNativeSeparators(QDir::cleanPath(path));

    if (text.startsWith(QStringLiteral("\\\\?\\"))) {
        return text.toStdWString();
    }

    if (text.startsWith(QStringLiteral("\\\\"))) {
        text = QStringLiteral("\\\\?\\UNC\\") + text.mid(2);
    } else if (text.size() >= 3 && text.at(1) == QLatin1Char(':') && text.at(2) == QLatin1Char('\\')) {
        text = QStringLiteral("\\\\?\\") + text;
    }

    return text.toStdWString();
}

DWORD attributesOf(const QString &path)
{
    return ::GetFileAttributesW(native(path).c_str());
}

bool isDirectory(DWORD attributes)
{
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0
        && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
}

class Handle
{
public:
    explicit Handle(HANDLE handle) : m_handle(handle) {}
    ~Handle() { close(); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;

    [[nodiscard]] bool valid() const { return m_handle != INVALID_HANDLE_VALUE; }
    [[nodiscard]] HANDLE get() const { return m_handle; }

    bool close()
    {
        if (!valid()) {
            return true;
        }
        const bool closed = ::CloseHandle(m_handle) != FALSE;
        m_handle = INVALID_HANDLE_VALUE;
        return closed;
    }

private:
    HANDLE m_handle;
};

// Removes the name through an open handle. The handle is opened on the
// name itself (a link is not followed) and the read-only attribute is
// ignored, as POSIX unlink does, without changing the attribute on other
// names of the same file.
bool deleteName(const QString &path, DWORD &error)
{
    Handle handle(::CreateFileW(
        native(path).c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));

    if (!handle.valid()) {
        error = ::GetLastError();
        return false;
    }

    // FileDispositionInfoEx (Windows 10 1809+). Declared here because the
    // SDK only exposes it for newer target versions than Qt requires.
    struct DispositionEx {
        ULONG flags;
    };
    constexpr auto dispositionExClass = static_cast<FILE_INFO_BY_HANDLE_CLASS>(21);
    constexpr ULONG deleteFlag = 0x1;
    constexpr ULONG posixSemantics = 0x2;
    constexpr ULONG ignoreReadOnly = 0x10;
    DispositionEx extended {deleteFlag | posixSemantics | ignoreReadOnly};

    if (::SetFileInformationByHandle(handle.get(), dispositionExClass, &extended, sizeof(extended))) {
        return true;
    }

    error = ::GetLastError();

    // Older Windows and some file systems (FAT, network shares) do not
    // know the extended form; fall back to the classic one below.
    if (error != ERROR_INVALID_PARAMETER && error != ERROR_INVALID_FUNCTION && error != ERROR_NOT_SUPPORTED) {
        return false;
    }

    FILE_DISPOSITION_INFO classic {};
    classic.DeleteFile = TRUE;

    if (::SetFileInformationByHandle(handle.get(), FileDispositionInfo, &classic, sizeof(classic))) {
        return true;
    }

    error = ::GetLastError();
    return false;
}
} // namespace

void writeExclusive(const QString &path, const QString &content, Mode mode)
{
    beforeChange(QStringLiteral("open"), path);

    // CREATE_NEW fails when any name, a link included, is already there.
    // The read-only attribute is applied after the content is written.
    Handle handle(::CreateFileW(
        native(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));

    if (!handle.valid()) {
        fail(::GetLastError(), QStringLiteral("open"), path);
    }

    // A file this call created and could not fill is removed again, so a
    // failed call leaves nothing behind.
    const auto abandon = [&](DWORD number) {
        handle.close();
        ::DeleteFileW(native(path).c_str());
        fail(number, QStringLiteral("write"), path);
    };

    try {
        beforeChange(QStringLiteral("write"), path);
    } catch (...) {
        handle.close();
        ::DeleteFileW(native(path).c_str());
        throw;
    }

    const QByteArray bytes = content.toUtf8();
    qsizetype written = 0;

    while (written < bytes.size()) {
        const auto chunk = static_cast<DWORD>(std::min<qsizetype>(bytes.size() - written, 1 << 30));
        DWORD count = 0;

        if (!::WriteFile(handle.get(), bytes.constData() + written, chunk, &count, nullptr)) {
            abandon(::GetLastError());
        }

        written += count;
    }

    if (!handle.close()) {
        const DWORD number = ::GetLastError();
        ::DeleteFileW(native(path).c_str());
        fail(number, QStringLiteral("write"), path);
    }

    if ((mode & 0222) == 0 && !::SetFileAttributesW(native(path).c_str(), FILE_ATTRIBUTE_READONLY)) {
        const DWORD number = ::GetLastError();
        ::DeleteFileW(native(path).c_str());
        fail(number, QStringLiteral("chmod"), path);
    }
}

void link(const QString &from, const QString &to)
{
    beforeChange(QStringLiteral("link"), from);

    if (!::CreateHardLinkW(native(to).c_str(), native(from).c_str(), nullptr)) {
        fail(::GetLastError(), QStringLiteral("link"), from, to);
    }
}

void unlink(const QString &path)
{
    beforeChange(QStringLiteral("unlink"), path);

    if (isDirectory(attributesOf(path))) {
        throw Error(Code::IsDirectory, QStringLiteral("unlink"), path);
    }

    DWORD error = 0;

    if (!deleteName(path, error)) {
        fail(error, QStringLiteral("unlink"), path);
    }
}

void rename(const QString &from, const QString &to)
{
    beforeChange(QStringLiteral("rename"), from);

    // POSIX rename never replaces a directory with a file.
    if (isDirectory(attributesOf(to))) {
        throw Error(Code::IsDirectory, QStringLiteral("rename"), from, to);
    }

    if (!::MoveFileExW(native(from).c_str(), native(to).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fail(::GetLastError(), QStringLiteral("rename"), from, to);
    }
}

void mkdir(const QString &path, Mode)
{
    beforeChange(QStringLiteral("mkdir"), path);

    if (!::CreateDirectoryW(native(path).c_str(), nullptr)) {
        fail(::GetLastError(), QStringLiteral("mkdir"), path);
    }
}

void rmdir(const QString &path)
{
    beforeChange(QStringLiteral("rmdir"), path);

    if (!::RemoveDirectoryW(native(path).c_str())) {
        fail(::GetLastError(), QStringLiteral("rmdir"), path);
    }
}

Mode mode(const QString &path)
{
    const DWORD attributes = attributesOf(path);

    if (attributes == INVALID_FILE_ATTRIBUTES) {
        fail(::GetLastError(), QStringLiteral("lstat"), path);
    }

    if (isDirectory(attributes)) {
        return 0777;
    }

    return (attributes & FILE_ATTRIBUTE_READONLY) != 0 ? 0444 : 0666;
}

// Windows ignores the read-only attribute on directories, so a directory
// counts as writable; access-control and lock failures surface as errors
// from the change itself and roll the transaction back.
bool writable(const QString &path)
{
    const DWORD attributes = attributesOf(path);

    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return false;
    }

    return isDirectory(attributes) || (attributes & FILE_ATTRIBUTE_READONLY) == 0;
}
} // namespace EditFileSystem
