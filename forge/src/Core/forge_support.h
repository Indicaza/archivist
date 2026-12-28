#pragma once

// Small, dependency-free building blocks shared by every part of Forge:
// its storage layout, atomic JSON files, identifiers, managed-path checks,
// artifact hashing and process inspection. Plain Qt Core.

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

namespace Forge
{
// Error categories every interface reports (FORGE.md#agent-capability-contract).
namespace Errors
{
inline const QString invalidArgument = QStringLiteral("invalid-argument");
inline const QString notFound = QStringLiteral("not-found");
inline const QString unauthorized = QStringLiteral("unauthorized");
inline const QString approvalRequired = QStringLiteral("approval-required");
inline const QString conflict = QStringLiteral("conflict");
inline const QString unavailable = QStringLiteral("unavailable");
inline const QString sourceError = QStringLiteral("source-error");
inline const QString buildFailed = QStringLiteral("build-failed");
inline const QString verificationFailed = QStringLiteral("verification-failed");
inline const QString integrity = QStringLiteral("integrity-error");
inline const QString storage = QStringLiteral("storage");
inline const QString cancelled = QStringLiteral("cancelled");
inline const QString internal = QStringLiteral("internal");
} // namespace Errors

struct Error
{
    QString category;
    QString message;
    QString hint;

    [[nodiscard]] bool isError() const { return !category.isEmpty(); }
    [[nodiscard]] QJsonObject toJson() const;
    static Error fromJson(const QJsonObject &object);
};

// A value or an error.
template<typename T>
struct Result
{
    std::optional<T> value;
    Error error;

    static Result ok(T v) { return {std::move(v), {}}; }
    static Result fail(QString category, QString message, QString hint = {})
    {
        return {std::nullopt, {std::move(category), std::move(message), std::move(hint)}};
    }
    static Result fail(Error e) { return {std::nullopt, std::move(e)}; }
    [[nodiscard]] bool ok() const { return value.has_value(); }
};

[[nodiscard]] QString nowIso();
[[nodiscard]] QDateTime parseIso(const QString &text);
// A short random lowercase token (base32, `length` characters).
[[nodiscard]] QString randomToken(int length = 6);
// Ids Forge mints: lowercase letters, digits and dashes, 3 to 64 long.
[[nodiscard]] bool validId(const QString &id);

// ---- Storage layout ---------------------------------------------------

// Forge's own folder (FORGE.md#where-things-live). ARCHIVIST_FORGE_HOME
// overrides it, which tests and demonstrations use.
class Home
{
public:
    explicit Home(QString root = defaultRoot());
    static QString defaultRoot();
    static bool pathsOverlap(const QString &a, const QString &b);

    [[nodiscard]] const QString &root() const { return m_root; }
    [[nodiscard]] QString path(const QString &relative) const;
    [[nodiscard]] QString settingsFile() const { return path(QStringLiteral("forge.json")); }
    [[nodiscard]] QString installationsDir() const { return path(QStringLiteral("registry/installations")); }
    [[nodiscard]] QString channelsFile() const { return path(QStringLiteral("registry/channels.json")); }
    [[nodiscard]] QString approvalsDir() const { return path(QStringLiteral("registry/approvals")); }
    [[nodiscard]] QString operationsDir() const { return path(QStringLiteral("operations")); }
    [[nodiscard]] QString installsDir() const { return path(QStringLiteral("installs")); }
    [[nodiscard]] QString profilesDir() const { return path(QStringLiteral("profiles")); }
    [[nodiscard]] QString workDir() const { return path(QStringLiteral("work")); }
    [[nodiscard]] QString verificationDir() const { return path(QStringLiteral("verification")); }
    [[nodiscard]] QString backupsDir() const { return path(QStringLiteral("backups")); }
    [[nodiscard]] QString runtimeDir() const { return path(QStringLiteral("runtime")); }
    [[nodiscard]] QString locksDir() const { return path(QStringLiteral("locks")); }
    [[nodiscard]] QString logsDir() const { return path(QStringLiteral("logs")); }

    // Creates the folders (owner-only where they can hold personal data).
    bool ensure(QString *error = nullptr) const;

    // True when `target` resolves (symlinks included) to a path strictly
    // inside `area`, which must itself be inside this home. Everything
    // Forge deletes passes this check first.
    [[nodiscard]] bool manages(const QString &area, const QString &target) const;

private:
    QString m_root;
};

// ---- Files ------------------------------------------------------------

// Reads a JSON object; a missing file is an empty result with no error,
// a damaged one is an error (never a crash, never silently "empty").
Result<QJsonObject> readJson(const QString &path);
// Writes atomically (QSaveFile: write, flush, rename). Private files get 0600.
bool writeJson(const QString &path, const QJsonObject &object, QString *error = nullptr, bool privateFile = false);
bool writeText(const QString &path, const QByteArray &bytes, QString *error = nullptr, bool privateFile = false);
// Appends one line; used for event and log streams.
bool appendLine(const QString &path, const QByteArray &line);
// The last `maxBytes` of a file, starting at a line boundary.
[[nodiscard]] QByteArray tail(const QString &path, qint64 maxBytes);

// Deletes `target` only when `home.manages(area, target)`; refuses
// symlinks that point elsewhere and reports what it refused.
bool removeManaged(const Home &home, const QString &area, const QString &target, QString *error = nullptr);

// Size of a folder in bytes (symlinks counted, not followed).
[[nodiscard]] qint64 directorySize(const QString &path);

// Windows without long paths refuses file names past 260 characters, and
// the deepest file of a build is a generated one under the QML tree. Says
// what to do when a build in `sourceDirectory` would cross `limit`; empty
// when it fits.
[[nodiscard]] QString buildPathProblem(const QString &sourceDirectory, int limit = 259);
[[nodiscard]] qint64 freeBytes(const QString &path);

// ---- Artifacts --------------------------------------------------------

struct TreeHash
{
    QString sha256;   // over the sorted (path, type, mode, content hash) list
    qint64 bytes = 0;
    int files = 0;
};
// Content identity of a folder: every regular file's SHA-256, symlink
// targets and executable bits, in path order. Two folders with the same
// hash hold the same artifact.
Result<TreeHash> hashTree(const QString &root);
Result<QString> hashFile(const QString &path);
// Copies a folder (preserving symlinks and permissions).
bool copyTree(const QString &from, const QString &to, QString *error = nullptr);

// ---- Processes --------------------------------------------------------

namespace Processes
{
[[nodiscard]] bool alive(qint64 pid);
// The executable a process runs, or empty when it can't be read.
[[nodiscard]] QString executableOf(qint64 pid);
// Processes whose executable is `executable` (resolved path compare).
[[nodiscard]] QList<qint64> runningExecutable(const QString &executable);
// Asks a process to quit (SIGTERM; WM_CLOSE on Windows), waits up to
// `graceMs`, then kills it. Returns true when it is gone.
bool stop(qint64 pid, int graceMs);
// Call before starting a detached process. On Windows a child started
// with redirected output still inherits every inheritable handle, the
// caller's own stdout and stderr pipes included, so whoever captures
// Forge's output (a script, an agent) would wait for the detached worker
// to exit. This marks Forge's standard handles as not inheritable.
void keepStandardHandlesPrivate();
// Kills a process group started with startInGroup (POSIX) or a job
// (Windows) and everything in it.
void killTree(qint64 pid);
// The process environment for anything Forge starts: no credentials, no
// ARCHIVIST_* overrides, nothing that points a child at another profile.
// Names removed are listed (never values).
QProcessEnvironment scrubbed(const QProcessEnvironment &base, QStringList *removed = nullptr);
bool credentialVariable(const QString &name);
// Lowers this process's (and its future children's) scheduling priority.
void lowerPriority();
} // namespace Processes
} // namespace Forge
