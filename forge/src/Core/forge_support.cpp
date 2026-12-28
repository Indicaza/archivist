#include "forge_support.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMutex>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QThread>
#include <QHash>

#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#include <tlhelp32.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifdef Q_OS_MACOS
#include <libproc.h>
#endif

namespace Forge
{
QJsonObject Error::toJson() const
{
    QJsonObject object{{QStringLiteral("category"), category}, {QStringLiteral("message"), message}};
    if (!hint.isEmpty()) {
        object.insert(QStringLiteral("hint"), hint);
    }
    return object;
}

Error Error::fromJson(const QJsonObject &object)
{
    return {object.value(QStringLiteral("category")).toString(), object.value(QStringLiteral("message")).toString(),
            object.value(QStringLiteral("hint")).toString()};
}

QString nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QDateTime parseIso(const QString &text)
{
    return QDateTime::fromString(text, Qt::ISODateWithMs);
}

QString randomToken(int length)
{
    static const char alphabet[] = "abcdefghjkmnpqrstvwxyz0123456789";
    QString token;
    for (int i = 0; i < length; ++i) {
        token.append(QLatin1Char(alphabet[QRandomGenerator::system()->bounded(int(sizeof(alphabet) - 1))]));
    }
    return token;
}

bool validId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9-]{2,63}$"));
    return pattern.match(id).hasMatch();
}

// ---- Home ---------------------------------------------------------------

Home::Home(QString root) : m_root(QDir::cleanPath(QDir(root).absolutePath())) {}

QString Home::defaultRoot()
{
    const QString configured = qEnvironmentVariable("ARCHIVIST_FORGE_HOME").trimmed();
    if (!configured.isEmpty()) {
        return QDir::cleanPath(QDir(configured).absolutePath());
    }
#if defined(Q_OS_MACOS)
    return QDir::home().filePath(QStringLiteral("Library/Application Support/Archivist Forge"));
#elif defined(Q_OS_WIN)
    const QString local = qEnvironmentVariable("LOCALAPPDATA");
    return QDir::cleanPath((local.isEmpty() ? QDir::homePath() + QStringLiteral("/AppData/Local") : local) + QStringLiteral("/Archivist Forge"));
#else
    const QString xdg = qEnvironmentVariable("XDG_DATA_HOME");
    return QDir::cleanPath((xdg.isEmpty() ? QDir::home().filePath(QStringLiteral(".local/share")) : xdg) + QStringLiteral("/archivist-forge"));
#endif
}

QString Home::path(const QString &relative) const
{
    return QDir::cleanPath(m_root + QLatin1Char('/') + relative);
}

static void makePrivate(const QString &path)
{
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
}

bool Home::ensure(QString *error) const
{
    const QStringList folders = {installationsDir(), approvalsDir(), operationsDir(), installsDir(), profilesDir(), workDir(),
                                 verificationDir(), backupsDir(), runtimeDir(), locksDir(), logsDir()};
    for (const QString &folder : folders) {
        if (!QDir().mkpath(folder)) {
            if (error) {
                *error = QStringLiteral("Can't create %1.").arg(folder);
            }
            return false;
        }
    }
    // Profiles and backups hold personal data and credentials.
    makePrivate(m_root);
    makePrivate(profilesDir());
    makePrivate(backupsDir());
    return true;
}

// Qt's canonicalFilePath resolves symbolic links but leaves Windows
// junctions in place, so a path reached through a junction would look
// like it is inside the folder holding the junction. This replaces every
// junction on the way with its target. A no-op where there are none.
static QString withoutJunctions(QString path)
{
    for (int hops = 0; hops < 32; ++hops) {
        bool replaced = false;
        int end = path.indexOf(QLatin1Char('/'), 1);
        while (true) {
            const QString prefix = end < 0 ? path : path.left(end);
            const QFileInfo info(prefix);
            if (info.isJunction()) {
                const QString target = QDir::cleanPath(info.junctionTarget());
                if (!target.isEmpty() && target != prefix) {
                    path = QDir::cleanPath(target + (end < 0 ? QString() : path.mid(end)));
                    replaced = true;
                    break;
                }
            }
            if (end < 0) {
                break;
            }
            end = path.indexOf(QLatin1Char('/'), end + 1);
        }
        if (!replaced) {
            break;
        }
    }
    return path;
}

static QString canonicalOrClean(const QString &path)
{
    // Resolve the nearest existing ancestor (macOS /var is /private/var).
    QString existing = QDir::cleanPath(QDir(path).absolutePath());
    QString rest;
    while (!QFileInfo::exists(existing) && !QFileInfo(existing).isSymLink()) {
        const QFileInfo info(existing);
        const QString parent = info.absolutePath();
        if (parent == existing) {
            break;
        }
        rest = QLatin1Char('/') + info.fileName() + rest;
        existing = parent;
    }
    const QString canonical = QFileInfo(existing).canonicalFilePath();
    return withoutJunctions(QDir::cleanPath((canonical.isEmpty() ? existing : canonical) + rest));
}

static bool strictlyInside(const QString &child, const QString &parent)
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    return child.startsWith(parent + QLatin1Char('/'), cs) && child.size() > parent.size() + 1;
}

bool Home::pathsOverlap(const QString &a, const QString &b)
{
    if (a.isEmpty() || b.isEmpty()) return false;
    QString left = canonicalOrClean(a);
    QString right = canonicalOrClean(b);
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    left = left.toCaseFolded();
    right = right.toCaseFolded();
#endif
    if (!left.endsWith(QLatin1Char('/'))) left += QLatin1Char('/');
    if (!right.endsWith(QLatin1Char('/'))) right += QLatin1Char('/');
    return left.startsWith(right) || right.startsWith(left);
}

bool Home::manages(const QString &area, const QString &target) const
{
    if (area.isEmpty() || target.isEmpty() || target.contains(QStringLiteral("/../")) || target.endsWith(QStringLiteral("/.."))) {
        return false;
    }
    const QString root = canonicalOrClean(m_root);
    const QString areaPath = canonicalOrClean(area);
    if (!strictlyInside(areaPath, root)) {
        return false;
    }
    // The target itself may be a symlink: judge where the link sits (its
    // parent resolved), never where it points.
    const QFileInfo info(target);
    const QString parent = canonicalOrClean(info.absolutePath());
    const QString resolvedTarget = QDir::cleanPath(parent + QLatin1Char('/') + info.fileName());
    return strictlyInside(resolvedTarget, areaPath);
}

// ---- Files --------------------------------------------------------------

Result<QJsonObject> readJson(const QString &path)
{
    QFile file(path);
    if (!file.exists()) {
        return Result<QJsonObject>::ok({});
    }
    if (!file.open(QIODevice::ReadOnly)) {
        return Result<QJsonObject>::fail(Errors::storage, QStringLiteral("Can't read %1.").arg(path));
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return Result<QJsonObject>::fail(Errors::integrity, QStringLiteral("%1 is damaged (%2).").arg(path, parseError.errorString()));
    }
    return Result<QJsonObject>::ok(document.object());
}

bool writeText(const QString &path, const QByteArray &bytes, QString *error, bool privateFile)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = QStringLiteral("Can't write %1: %2").arg(path, file.errorString());
        }
        return false;
    }
    file.write(bytes);
    if (privateFile) {
        file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
    if (!file.commit()) {
        if (error) {
            *error = QStringLiteral("Can't write %1: %2").arg(path, file.errorString());
        }
        return false;
    }
    return true;
}

bool writeJson(const QString &path, const QJsonObject &object, QString *error, bool privateFile)
{
    return writeText(path, QJsonDocument(object).toJson(QJsonDocument::Indented), error, privateFile);
}

bool appendLine(const QString &path, const QByteArray &line)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        return false;
    }
    file.write(line);
    if (!line.endsWith('\n')) {
        file.write("\n");
    }
    return true;
}

QByteArray tail(const QString &path, qint64 maxBytes)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const qint64 size = file.size();
    if (size > maxBytes) {
        file.seek(size - maxBytes);
        QByteArray bytes = file.readAll();
        const int newline = bytes.indexOf('\n');
        return newline >= 0 ? bytes.mid(newline + 1) : bytes;
    }
    return file.readAll();
}

namespace {
// Removes a link itself, never what it points to. A Windows junction or
// directory symlink is a directory entry, removed with rmdir.
bool removeLink(const QString &path)
{
    return QFile::remove(path) || QDir().rmdir(path);
}

// Deletes `path` and what is inside it without ever descending into a
// symbolic link or a junction: those are removed as links. Qt's
// removeRecursively isn't relied on for junctions.
bool removeTree(const QString &path)
{
    const QFileInfo info(path);
    if (info.isSymLink() || info.isJunction()) {
        return removeLink(path);
    }
    if (!info.exists()) {
        return true;
    }
    if (!info.isDir()) {
        if (QFile::remove(path)) {
            return true;
        }
        // Read-only files (Git objects, on Windows) need the bit cleared.
        QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::WriteOwner | QFileDevice::WriteUser);
        return QFile::remove(path);
    }
    bool ok = true;
    const QFileInfoList entries = QDir(path).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QFileInfo &entry : entries) {
        ok = removeTree(entry.absoluteFilePath()) && ok;
    }
    return QDir().rmdir(path) && ok;
}
} // namespace

bool removeManaged(const Home &home, const QString &area, const QString &target, QString *error)
{
    if (!home.manages(area, target)) {
        if (error) {
            *error = QStringLiteral("Refused to remove %1: it is not inside Forge's %2 folder.").arg(target, QFileInfo(area).fileName());
        }
        return false;
    }
    if (!removeTree(target)) {
        if (error) {
            *error = QStringLiteral("Some files in %1 could not be removed (in use or read-only).").arg(target);
        }
        return false;
    }
    return true;
}

QString buildPathProblem(const QString &sourceDirectory, int limit)
{
    // Qt's QML cache mirrors frontend/qml under the build folder:
    // build/frontend-package/.rcc/qmlcache/archivist-qt_qml/<path>_qml.cpp.aotstats
    const QString qmlRoot = QDir(sourceDirectory).filePath(QStringLiteral("frontend/qml"));
    int longest = 0;
    QDirIterator files(qmlRoot, {QStringLiteral("*.qml")}, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        longest = qMax(longest, int(QDir(qmlRoot).relativeFilePath(files.next()).size()));
    }
    if (longest == 0) {
        return {};
    }
    const int deepest = int(QDir::cleanPath(sourceDirectory).size())
        + int(qstrlen("/build/frontend-package/.rcc/qmlcache/archivist-qt_qml/")) + longest + int(qstrlen("_qml.cpp.aotstats")) - int(qstrlen(".qml"));
    if (deepest <= limit) {
        return {};
    }
    return QStringLiteral("Forge's folder is %1 characters too deep for Windows' %2-character file name limit: the build would fail part-way. "
                          "Move Forge's home to a shorter path (ARCHIVIST_FORGE_HOME or --home), for example C:\\Forge.")
        .arg(deepest - limit).arg(limit + 1);
}

qint64 directorySize(const QString &path)
{
    qint64 total = 0;
    QDirIterator it(path, QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        if (!info.isSymLink()) {
            total += info.size();
        }
    }
    return total;
}

qint64 freeBytes(const QString &path)
{
    QString existing = path;
    while (!QFileInfo::exists(existing) && QFileInfo(existing).absolutePath() != existing) {
        existing = QFileInfo(existing).absolutePath();
    }
    return QStorageInfo(existing).bytesAvailable();
}

// ---- Artifacts ----------------------------------------------------------

Result<QString> hashFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return Result<QString>::fail(Errors::integrity, QStringLiteral("Can't read %1.").arg(path));
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        return Result<QString>::fail(Errors::integrity, QStringLiteral("Can't read %1.").arg(path));
    }
    return Result<QString>::ok(QString::fromLatin1(hash.result().toHex()));
}

Result<TreeHash> hashTree(const QString &root)
{
    if (!QFileInfo(root).isDir()) {
        return Result<TreeHash>::fail(Errors::integrity, QStringLiteral("The artifact folder %1 is missing.").arg(root));
    }
    QStringList entries;
    TreeHash tree;
    const QDir base(root);
    QDirIterator it(root, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        const QString relative = base.relativeFilePath(info.filePath());
        if (info.isSymLink()) {
            entries.append(QStringLiteral("L %1 -> %2").arg(relative, info.symLinkTarget().isEmpty() ? QString() : base.relativeFilePath(info.symLinkTarget())));
        } else if (info.isDir()) {
            entries.append(QStringLiteral("D %1").arg(relative));
        } else {
            const Result<QString> file = hashFile(info.filePath());
            if (!file.ok()) {
                return Result<TreeHash>::fail(file.error);
            }
            const bool executable = info.permission(QFileDevice::ExeOwner);
            entries.append(QStringLiteral("F %1 %2 %3").arg(relative, executable ? QStringLiteral("x") : QStringLiteral("-"), *file.value));
            tree.bytes += info.size();
            tree.files += 1;
        }
    }
    std::sort(entries.begin(), entries.end());
    tree.sha256 = QString::fromLatin1(QCryptographicHash::hash(entries.join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha256).toHex());
    return Result<TreeHash>::ok(tree);
}

bool copyTree(const QString &from, const QString &to, QString *error)
{
    const QDir source(from);
    if (!QDir().mkpath(to)) {
        if (error) {
            *error = QStringLiteral("Can't create %1.").arg(to);
        }
        return false;
    }
    QDirIterator it(from, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        const QString relative = source.relativeFilePath(info.filePath());
        const QString destination = QDir(to).filePath(relative);
        if (info.isSymLink()) {
            QDir().mkpath(QFileInfo(destination).absolutePath());
#ifdef Q_OS_WIN
            if (!QFile::copy(info.filePath(), destination)) {
#else
            const QByteArray link = QFile::encodeName(info.symLinkTarget());
            // Keep relative links relative, as the source had them.
            char buffer[4096];
            const ssize_t length = ::readlink(QFile::encodeName(info.filePath()).constData(), buffer, sizeof(buffer) - 1);
            const QByteArray raw = length > 0 ? QByteArray(buffer, int(length)) : link;
            if (::symlink(raw.constData(), QFile::encodeName(destination).constData()) != 0) {
#endif
                if (error) {
                    *error = QStringLiteral("Can't copy the link %1.").arg(relative);
                }
                return false;
            }
        } else if (info.isDir()) {
            if (!QDir().mkpath(destination)) {
                if (error) {
                    *error = QStringLiteral("Can't create %1.").arg(destination);
                }
                return false;
            }
        } else {
            QDir().mkpath(QFileInfo(destination).absolutePath());
            if (!QFile::copy(info.filePath(), destination)) {
                if (error) {
                    *error = QStringLiteral("Can't copy %1 (disk full or read-only?).").arg(relative);
                }
                return false;
            }
            QFile::setPermissions(destination, info.permissions());
        }
    }
    return true;
}

// ---- Processes ----------------------------------------------------------

namespace Processes
{
bool alive(qint64 pid)
{
    if (pid <= 0) {
        return false;
    }
#ifdef Q_OS_WIN
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!process) {
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    DWORD code = 0;
    const bool running = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
    CloseHandle(process);
    return running;
#else
    if (::kill(pid_t(pid), 0) == 0 || errno == EPERM) {
#ifdef Q_OS_LINUX
        // A zombie has exited but not been reaped.
        QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
        if (stat.open(QIODevice::ReadOnly)) {
            const QByteArray text = stat.readAll();
            const int close = text.lastIndexOf(')');
            if (close > 0 && close + 2 < text.size() && text.at(close + 2) == 'Z') {
                return false;
            }
        }
#endif
        return true;
    }
    return false;
#endif
}

QString executableOf(qint64 pid)
{
    if (pid <= 0) {
        return {};
    }
#if defined(Q_OS_WIN)
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!process) {
        return {};
    }
    wchar_t buffer[MAX_PATH * 4];
    DWORD size = DWORD(std::size(buffer));
    QString path;
    if (QueryFullProcessImageNameW(process, 0, buffer, &size)) {
        path = QDir::cleanPath(QDir::fromNativeSeparators(QString::fromWCharArray(buffer, int(size))));
    }
    CloseHandle(process);
    return path;
#elif defined(Q_OS_MACOS)
    char buffer[PROC_PIDPATHINFO_MAXSIZE];
    if (proc_pidpath(int(pid), buffer, sizeof(buffer)) <= 0) {
        return {};
    }
    return QDir::cleanPath(QString::fromUtf8(buffer));
#else
    QString target = QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).symLinkTarget();
    target.remove(QStringLiteral(" (deleted)"));
    return QDir::cleanPath(target);
#endif
}

static QString canonical(const QString &path)
{
    const QString resolved = QFileInfo(path).canonicalFilePath();
    return resolved.isEmpty() ? QDir::cleanPath(path) : resolved;
}

QList<qint64> runningExecutable(const QString &executable)
{
    QList<qint64> found;
    const QString wanted = canonical(executable);
#if defined(Q_OS_WIN)
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return found;
    }
    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);
    const QString name = QFileInfo(executable).fileName();
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (QString::fromWCharArray(entry.szExeFile).compare(name, Qt::CaseInsensitive) != 0) {
            continue;
        }
        if (canonical(executableOf(entry.th32ProcessID)).compare(wanted, Qt::CaseInsensitive) == 0) {
            found.append(entry.th32ProcessID);
        }
    }
    CloseHandle(snapshot);
#elif defined(Q_OS_MACOS)
    QList<int> pids(4096);
    const int bytes = proc_listallpids(pids.data(), int(pids.size() * sizeof(int)));
    for (int i = 0; i < bytes / int(sizeof(int)); ++i) {
        if (pids[i] > 0 && canonical(executableOf(pids[i])) == wanted) {
            found.append(pids[i]);
        }
    }
#else
    const QStringList entries = QDir(QStringLiteral("/proc")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &entry : entries) {
        bool numeric = false;
        const qint64 pid = entry.toLongLong(&numeric);
        if (numeric && alive(pid) && canonical(executableOf(pid)) == wanted) {
            found.append(pid);
        }
    }
#endif
    return found;
}

#ifdef Q_OS_WIN
static BOOL CALLBACK closeWindowsOf(HWND window, LPARAM pid)
{
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner == DWORD(pid) && IsWindowVisible(window)) {
        PostMessageW(window, WM_CLOSE, 0, 0);
    }
    return TRUE;
}
#endif

bool stop(qint64 pid, int graceMs)
{
    if (!alive(pid)) {
        return true;
    }
#ifdef Q_OS_WIN
    EnumWindows(closeWindowsOf, LPARAM(pid));
#else
    ::kill(pid_t(pid), SIGTERM);
#endif
    for (int waited = 0; waited < graceMs; waited += 100) {
        if (!alive(pid)) {
            return true;
        }
        QThread::msleep(100);
    }
#ifdef Q_OS_WIN
    HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(pid));
    if (process) {
        TerminateProcess(process, 1);
        CloseHandle(process);
    }
#else
    ::kill(pid_t(pid), SIGKILL);
#endif
    for (int waited = 0; waited < 3000; waited += 100) {
        if (!alive(pid)) {
            return true;
        }
        QThread::msleep(100);
    }
    return !alive(pid);
}

void keepStandardHandlesPrivate()
{
#ifdef Q_OS_WIN
    for (const DWORD which : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
        const HANDLE handle = GetStdHandle(which);
        if (handle && handle != INVALID_HANDLE_VALUE) {
            SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0);
        }
    }
#endif
}

void killTree(qint64 pid)
{
    if (pid <= 0) {
        return;
    }
#ifdef Q_OS_WIN
    // taskkill /T walks the parent chain Windows recorded.
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    std::wstring command = L"taskkill.exe /F /T /PID " + std::to_wstring(pid);
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info)) {
        WaitForSingleObject(info.hProcess, 10000);
        CloseHandle(info.hProcess);
        CloseHandle(info.hThread);
    }
#else
    ::kill(-pid_t(pid), SIGTERM);
    for (int waited = 0; waited < 3000 && ::kill(-pid_t(pid), 0) == 0; waited += 100) {
        QThread::msleep(100);
    }
    ::kill(-pid_t(pid), SIGKILL);
#endif
}

bool credentialVariable(const QString &name)
{
    static const QStringList prefixes = {
        QStringLiteral("OPENAI_"), QStringLiteral("ANTHROPIC_"), QStringLiteral("AZURE_OPENAI_"), QStringLiteral("GEMINI_"),
        QStringLiteral("GOOGLE_API_"), QStringLiteral("MISTRAL_"), QStringLiteral("GROQ_"), QStringLiteral("OPENROUTER_"),
        QStringLiteral("OLLAMA_"), QStringLiteral("HF_"), QStringLiteral("AWS_"), QStringLiteral("AUTH0_"),
    };
    static const QStringList suffixes = {QStringLiteral("_API_KEY"), QStringLiteral("_ACCESS_TOKEN"), QStringLiteral("_AUTH_TOKEN"),
                                         QStringLiteral("_SECRET_KEY"), QStringLiteral("_SECRET"), QStringLiteral("_PASSWORD"),
                                         QStringLiteral("_TOKEN")};
    const QString upper = name.toUpper();
    if (upper == QLatin1String("OPENAI_BASE_URL") || upper == QLatin1String("OLLAMA_HOST")) {
        return false; // configuration, not a credential
    }
    for (const QString &prefix : prefixes) {
        if (upper.startsWith(prefix)) {
            return true;
        }
    }
    for (const QString &suffix : suffixes) {
        if (upper.endsWith(suffix)) {
            return true;
        }
    }
    return false;
}

QProcessEnvironment scrubbed(const QProcessEnvironment &base, QStringList *removed)
{
    QProcessEnvironment env;
    const QStringList names = base.keys();
    for (const QString &name : names) {
        const QString upper = name.toUpper();
        const bool drop = upper.startsWith(QStringLiteral("ARCHIVIST_")) || credentialVariable(name)
            || upper == QLatin1String("QML_DISK_CACHE_PATH") || upper.startsWith(QStringLiteral("QSG_RHI_PIPELINE_CACHE"));
        if (drop) {
            if (removed) {
                removed->append(name);
            }
            continue;
        }
        env.insert(name, base.value(name));
    }
    return env;
}

void lowerPriority()
{
#ifdef Q_OS_WIN
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
#else
    errno = 0;
    const int current = ::getpriority(PRIO_PROCESS, 0);
    if (errno == 0 && current < 10) {
        ::setpriority(PRIO_PROCESS, 0, 10);
    }
#endif
}
} // namespace Processes
} // namespace Forge
