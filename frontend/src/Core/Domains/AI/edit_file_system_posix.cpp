// EditFileSystem on macOS and Linux: the POSIX calls the transactions have
// always made.
#include "edit_file_system.h"

#include <QFile>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace EditFileSystem
{
namespace
{
Code codeFor(int number)
{
    switch (number) {
    case EEXIST: return Code::Exists;
    case ENOENT: return Code::NotFound;
    case ENOTDIR: return Code::NotDirectory;
    case ELOOP: return Code::Loop;
    case EACCES: return Code::Access;
    case EPERM: return Code::Permission;
    case ENOTEMPTY: return Code::NotEmpty;
    case EISDIR: return Code::IsDirectory;
    case EXDEV: return Code::CrossDevice;
    case ENOSPC: return Code::NoSpace;
    case EIO: return Code::Io;
    default: return Code::Other;
    }
}

[[noreturn]] void fail(int number, const QString &syscall, const QString &path, const QString &destination = {})
{
    const QString detail = QStringLiteral("E%1: %2").arg(number).arg(QString::fromLocal8Bit(std::strerror(number)).toLower());
    throw Error(codeFor(number), syscall, path, destination, detail);
}

QByteArray native(const QString &path)
{
    return QFile::encodeName(path);
}

void check(int result, const QString &syscall, const QString &path, const QString &destination = {})
{
    if (result != 0) {
        fail(errno, syscall, path, destination);
    }
}
} // namespace

void writeExclusive(const QString &path, const QString &content, Mode mode)
{
    beforeChange(QStringLiteral("open"), path);
    const int descriptor = ::open(native(path).constData(), O_WRONLY | O_CREAT | O_EXCL, static_cast<mode_t>(mode));

    if (descriptor < 0) {
        fail(errno, QStringLiteral("open"), path);
    }

    const QByteArray bytes = content.toUtf8();
    qsizetype written = 0;

    // A file this call created and could not fill is removed again, so a
    // failed call leaves nothing behind.
    const auto abandon = [&](int number) {
        ::close(descriptor);
        ::unlink(native(path).constData());
        fail(number, QStringLiteral("write"), path);
    };

    try {
        beforeChange(QStringLiteral("write"), path);
    } catch (...) {
        ::close(descriptor);
        ::unlink(native(path).constData());
        throw;
    }

    while (written < bytes.size()) {
        const ssize_t result = ::write(descriptor, bytes.constData() + written, static_cast<size_t>(bytes.size() - written));

        if (result < 0) {
            abandon(errno);
        }

        written += result;
    }

    if (::close(descriptor) != 0) {
        const int number = errno;
        ::unlink(native(path).constData());
        fail(number, QStringLiteral("write"), path);
    }
}

void link(const QString &from, const QString &to)
{
    beforeChange(QStringLiteral("link"), from);
    check(::link(native(from).constData(), native(to).constData()), QStringLiteral("link"), from, to);
}

void unlink(const QString &path)
{
    beforeChange(QStringLiteral("unlink"), path);
    check(::unlink(native(path).constData()), QStringLiteral("unlink"), path);
}

void rename(const QString &from, const QString &to)
{
    beforeChange(QStringLiteral("rename"), from);
    check(::rename(native(from).constData(), native(to).constData()), QStringLiteral("rename"), from, to);
}

void mkdir(const QString &path, Mode mode)
{
    beforeChange(QStringLiteral("mkdir"), path);
    check(::mkdir(native(path).constData(), static_cast<mode_t>(mode)), QStringLiteral("mkdir"), path);
}

void rmdir(const QString &path)
{
    beforeChange(QStringLiteral("rmdir"), path);
    check(::rmdir(native(path).constData()), QStringLiteral("rmdir"), path);
}

Mode mode(const QString &path)
{
    struct stat info {};
    check(::lstat(native(path).constData(), &info), QStringLiteral("lstat"), path);
    return static_cast<Mode>(info.st_mode & 07777);
}

bool writable(const QString &path)
{
    return ::access(native(path).constData(), W_OK) == 0;
}
} // namespace EditFileSystem
