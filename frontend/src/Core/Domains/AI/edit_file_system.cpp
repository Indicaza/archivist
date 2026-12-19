#include "edit_file_system.h"

namespace EditFileSystem
{
namespace
{
FaultHook &faultHook()
{
    static FaultHook hook;
    return hook;
}

QString codeName(Code code, const QString &detail)
{
    switch (code) {
    case Code::Exists: return QStringLiteral("EEXIST");
    case Code::NotFound: return QStringLiteral("ENOENT");
    case Code::NotDirectory: return QStringLiteral("ENOTDIR");
    case Code::Loop: return QStringLiteral("ELOOP");
    case Code::Access: return QStringLiteral("EACCES");
    case Code::Permission: return QStringLiteral("EPERM");
    case Code::NotEmpty: return QStringLiteral("ENOTEMPTY");
    case Code::IsDirectory: return QStringLiteral("EISDIR");
    case Code::CrossDevice: return QStringLiteral("EXDEV");
    case Code::NoSpace: return QStringLiteral("ENOSPC");
    case Code::Io: return QStringLiteral("EIO");
    case Code::Busy: return QStringLiteral("EBUSY");
    case Code::Other: break;
    }
    return detail.section(QLatin1Char(':'), 0, 0);
}

QString description(Code code, const QString &detail)
{
    switch (code) {
    case Code::Exists: return QStringLiteral("file already exists");
    case Code::NotFound: return QStringLiteral("no such file or directory");
    case Code::NotDirectory: return QStringLiteral("not a directory");
    case Code::Loop: return QStringLiteral("too many symbolic links encountered");
    case Code::Access: return QStringLiteral("permission denied");
    case Code::Permission: return QStringLiteral("operation not permitted");
    case Code::NotEmpty: return QStringLiteral("directory not empty");
    case Code::IsDirectory: return QStringLiteral("illegal operation on a directory");
    case Code::CrossDevice: return QStringLiteral("cross-device link not permitted");
    case Code::NoSpace: return QStringLiteral("no space left on device");
    case Code::Io: return QStringLiteral("i/o error");
    case Code::Busy: return QStringLiteral("resource busy or locked");
    case Code::Other: break;
    }
    return detail.section(QLatin1Char(':'), 1).trimmed();
}
} // namespace

// For Code::Other, `detail` is "<platform code>: <description>".
Error::Error(Code code, const QString &syscall, const QString &path, const QString &destination, const QString &detail)
    : std::runtime_error(std::string())
    , m_kind(code)
    , m_code(codeName(code, detail))
{
    m_message = QStringLiteral("%1: %2, %3 '%4'").arg(m_code, description(code, detail), syscall, path);

    if (!destination.isEmpty()) {
        m_message += QStringLiteral(" -> '%1'").arg(destination);
    }
}

const char *Error::what() const noexcept
{
    m_utf8 = m_message.toUtf8();
    return m_utf8.constData();
}

void setFaultHookForTesting(FaultHook hook)
{
    faultHook() = std::move(hook);
}

void beforeChange(const QString &syscall, const QString &path)
{
    if (faultHook()) {
        faultHook()(syscall, path);
    }
}
} // namespace EditFileSystem
