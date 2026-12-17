#pragma once

#include <QString>

#include <functional>
#include <stdexcept>

// The filesystem calls an AI edit transaction makes, behind one small
// interface so each platform can implement them with its own primitives
// (edit_file_system_posix.cpp, edit_file_system_windows.cpp). Every call either does
// exactly what it says or throws Error and changes nothing: none of them
// replaces or follows something it did not expect.
namespace EditFileSystem
{
// Permission bits as the platform reports them: POSIX mode bits (07777)
// on macOS and Linux. Windows reports 0444 or 0666 for a file, from its
// read-only attribute, and 0777 for a directory.
using Mode = unsigned int;
inline constexpr Mode defaultFileMode = 0666;
inline constexpr Mode defaultDirectoryMode = 0777;

// What went wrong, independent of errno or GetLastError.
enum class Code {
    Exists,
    NotFound,
    NotDirectory,
    Loop,
    Access,
    Permission,
    NotEmpty,
    IsDirectory,
    CrossDevice,
    NoSpace,
    Io,
    // Another program holds the file open or locked (Windows).
    Busy,
    Other,
};

// A failed call, shaped like a Node ErrnoException message:
// "EEXIST: file already exists, open '<path>'".
class Error final : public std::runtime_error
{
public:
    Error(Code code, const QString &syscall, const QString &path, const QString &destination = {}, const QString &detail = {});

    [[nodiscard]] const char *what() const noexcept override;
    [[nodiscard]] Code kind() const noexcept { return m_kind; }
    // "EEXIST", "ENOENT", …; for Code::Other the platform's own code.
    [[nodiscard]] const QString &code() const noexcept { return m_code; }
    [[nodiscard]] const QString &message() const noexcept { return m_message; }

private:
    Code m_kind;
    QString m_code;
    QString m_message;
    mutable QByteArray m_utf8;
};

// Creates `path` and writes `content` (UTF-8). Fails with Exists when
// anything, a link included, is already there.
void writeExclusive(const QString &path, const QString &content, Mode mode = defaultFileMode);
// Gives the file at `from` a second name `to`. Fails with Exists when `to`
// is taken: a rename that can never overwrite.
void link(const QString &from, const QString &to);
// Removes a file name (not a directory).
void unlink(const QString &path);
// Moves `from` over `to` in one step, replacing `to` if it is a file.
void rename(const QString &from, const QString &to);
// Creates one directory; its parent must exist.
void mkdir(const QString &path, Mode mode = defaultDirectoryMode);
// Removes an empty directory.
void rmdir(const QString &path);
// The permission bits of `path` itself (a link is not followed).
[[nodiscard]] Mode mode(const QString &path);
// True when the current user may write to the file or directory.
[[nodiscard]] bool writable(const QString &path);

// Tests only: called with the call's name ("open", "write", "link",
// "unlink", "rename", "mkdir", "rmdir") and path before each change, so a
// test can throw Error to inject a failure at an exact step. Pass {} to
// clear it.
using FaultHook = std::function<void(const QString &syscall, const QString &path)>;
void setFaultHookForTesting(FaultHook hook);
// Runs the hook, if one is set. Each implementation calls this first.
void beforeChange(const QString &syscall, const QString &path);
} // namespace EditFileSystem
