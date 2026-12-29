#include "forge_sources.h"

#include <QTemporaryDir>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>

namespace Forge
{
QString Source::spec() const
{
    if (kind == QLatin1String("main")) {
        return QStringLiteral("main");
    }
    return kind + QLatin1Char(':') + ref;
}

QJsonObject Source::toJson() const
{
    QJsonObject o{{QStringLiteral("kind"), kind}, {QStringLiteral("ref"), ref}, {QStringLiteral("spec"), spec()},
                  {QStringLiteral("label"), label}, {QStringLiteral("sha"), sha}, {QStringLiteral("summary"), summary},
                  {QStringLiteral("author"), author}, {QStringLiteral("committedAt"), committedAt},
                  {QStringLiteral("dirty"), dirty}, {QStringLiteral("untracked"), untracked}};
    if (!worktreePath.isEmpty()) {
        o.insert(QStringLiteral("worktreePath"), worktreePath);
    }
    if (!snapshotSha.isEmpty()) {
        o.insert(QStringLiteral("snapshotSha"), snapshotSha);
    }
    if (prNumber > 0) {
        o.insert(QStringLiteral("pr"), QJsonObject{{QStringLiteral("number"), prNumber}, {QStringLiteral("title"), prTitle},
                                                   {QStringLiteral("author"), prAuthor}});
    }
    return o;
}

Source Source::fromJson(const QJsonObject &o)
{
    Source s;
    s.kind = o.value(QStringLiteral("kind")).toString();
    s.ref = o.value(QStringLiteral("ref")).toString();
    s.label = o.value(QStringLiteral("label")).toString();
    s.sha = o.value(QStringLiteral("sha")).toString();
    s.summary = o.value(QStringLiteral("summary")).toString();
    s.author = o.value(QStringLiteral("author")).toString();
    s.committedAt = o.value(QStringLiteral("committedAt")).toString();
    s.dirty = o.value(QStringLiteral("dirty")).toBool();
    s.untracked = o.value(QStringLiteral("untracked")).toInt();
    s.worktreePath = o.value(QStringLiteral("worktreePath")).toString();
    s.snapshotSha = o.value(QStringLiteral("snapshotSha")).toString();
    const QJsonObject pr = o.value(QStringLiteral("pr")).toObject();
    s.prNumber = pr.value(QStringLiteral("number")).toInt();
    s.prTitle = pr.value(QStringLiteral("title")).toString();
    s.prAuthor = pr.value(QStringLiteral("author")).toString();
    return s;
}

Git::Git(QString repository, QString remote) : m_repository(std::move(repository)), m_remote(std::move(remote)) {}

Git::Run Git::run(const QStringList &args, int timeoutMs, const QString &workingDirectory, const QProcessEnvironment &extra) const
{
    Run result;
    QProcess process;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // Never wait for a password prompt; fail fast and say so.
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    env.insert(QStringLiteral("GCM_INTERACTIVE"), QStringLiteral("never"));
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    for (const QString &key : extra.keys()) {
        env.insert(key, extra.value(key));
    }
    process.setProcessEnvironment(env);
    process.setWorkingDirectory(workingDirectory.isEmpty() ? m_repository : workingDirectory);
    process.start(QStringLiteral("git"), args);
    if (!process.waitForStarted(10000)) {
        result.err = "git could not be started (is Git installed and on PATH?)";
        return result;
    }
    process.closeWriteChannel();
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(2000);
        result.timedOut = true;
    }
    result.exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    result.out = process.readAllStandardOutput();
    result.err = process.readAllStandardError();
    return result;
}

Error Git::classify(const Run &run, const QString &what)
{
    const QString err = QString::fromUtf8(run.err).trimmed();
    if (run.timedOut) {
        return {Errors::unavailable, QStringLiteral("%1 timed out.").arg(what), QStringLiteral("Check the network connection, then retry.")};
    }
    static const QRegularExpression auth(QStringLiteral("Authentication failed|could not read Username|Permission denied \\(publickey\\)|terminal prompts disabled|403"),
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression offline(QStringLiteral("Could not resolve host|unable to access|Network is unreachable|Connection timed out|Failed to connect"),
                                            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression missing(QStringLiteral("couldn't find remote ref|unknown revision|bad revision|not a valid object|does not exist|ambiguous argument"),
                                            QRegularExpression::CaseInsensitiveOption);
    if (auth.match(err).hasMatch()) {
        return {Errors::unauthorized, QStringLiteral("%1 needs Git authentication.").arg(what),
                QStringLiteral("Sign in the way you normally use Git (gh auth login, a credential helper or an SSH key), then retry. Local branches and commits build without it.")};
    }
    if (offline.match(err).hasMatch()) {
        return {Errors::unavailable, QStringLiteral("%1 needs the network, which isn't reachable.").arg(what),
                QStringLiteral("Local branches, commits and worktrees still build offline.")};
    }
    if (missing.match(err).hasMatch()) {
        return {Errors::notFound, QStringLiteral("%1: not found.").arg(what), err.left(300)};
    }
    return {Errors::sourceError, QStringLiteral("%1 failed.").arg(what), err.left(300)};
}

Result<QString> Git::checkRepository() const
{
    if (m_repository.isEmpty()) {
        return Result<QString>::fail(Errors::notFound, QStringLiteral("No development checkout is set."),
                                     QStringLiteral("Choose your Archivist checkout in Settings."));
    }
    if (!QFileInfo(m_repository).isDir()) {
        return Result<QString>::fail(Errors::notFound, QStringLiteral("The development checkout %1 is missing or was moved.").arg(m_repository),
                                     QStringLiteral("Choose its new location in Settings. Installed builds still launch and recover without it."));
    }
    const Run top = run({QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")}, 10000);
    if (!top.ok()) {
        return Result<QString>::fail(Errors::notFound, QStringLiteral("%1 is not a Git checkout.").arg(m_repository));
    }
    const QString root = QDir::cleanPath(QString::fromUtf8(top.out).trimmed());
    if (!QFileInfo::exists(QDir(root).filePath(QStringLiteral("frontend/CMakeLists.txt")))) {
        return Result<QString>::fail(Errors::notFound, QStringLiteral("%1 doesn't look like an Archivist checkout.").arg(root));
    }
    return Result<QString>::ok(root);
}

QString Git::defaultBranch() const
{
    const Run head = run({QStringLiteral("symbolic-ref"), QStringLiteral("--short"), QStringLiteral("refs/remotes/%1/HEAD").arg(m_remote)}, 5000);
    if (head.ok()) {
        const QString name = QString::fromUtf8(head.out).trimmed();
        const int slash = name.indexOf(QLatin1Char('/'));
        if (slash > 0) {
            return name.mid(slash + 1);
        }
    }
    return QStringLiteral("main");
}

static const QString logFormat = QStringLiteral("%H%x1f%s%x1f%an%x1f%cI");

Source Git::describe(const QString &sha, Source base) const
{
    const Run show = run({QStringLiteral("show"), QStringLiteral("-s"), QStringLiteral("--format=") + logFormat, sha}, 10000);
    if (show.ok()) {
        const QStringList parts = QString::fromUtf8(show.out).trimmed().split(QChar(0x1f));
        if (parts.size() == 4) {
            base.sha = parts[0];
            if (base.summary.isEmpty()) {
                base.summary = parts[1];
            }
            base.author = parts[2];
            base.committedAt = parts[3];
        }
    }
    return base;
}

QList<Source> Git::list() const
{
    QList<Source> sources;
    const QString mainBranch = defaultBranch();
    const Run tabbed = run({QStringLiteral("for-each-ref"), QStringLiteral("--sort=-committerdate"),
                            QStringLiteral("--format=%(refname)\t%(objectname)\t%(subject)\t%(authorname)\t%(committerdate:iso-strict)"),
                            QStringLiteral("refs/heads"), QStringLiteral("refs/remotes/%1").arg(m_remote)},
                           20000);
    bool haveMain = false;
    for (const QString &line : QString::fromUtf8(tabbed.out).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QStringList f = line.split(QLatin1Char('\t'));
        if (f.size() < 5) {
            continue;
        }
        Source s;
        s.sha = f[1];
        s.summary = f[2];
        s.author = f[3];
        s.committedAt = f[4];
        const QString remotePrefix = QStringLiteral("refs/remotes/%1/").arg(m_remote);
        if (f[0].startsWith(QStringLiteral("refs/heads/"))) {
            s.kind = QStringLiteral("branch");
            s.ref = f[0].mid(11);
        } else if (f[0].startsWith(remotePrefix)) {
            s.kind = QStringLiteral("remote");
            s.ref = f[0].mid(remotePrefix.size());
            if (s.ref == QLatin1String("HEAD")) {
                continue;
            }
        } else {
            continue;
        }
        s.label = s.kind == QLatin1String("remote") ? m_remote + QLatin1Char('/') + s.ref : s.ref;
        if (s.kind == QLatin1String("remote") && s.ref == mainBranch) {
            Source main = s;
            main.kind = QStringLiteral("main");
            main.ref = mainBranch;
            main.label = QStringLiteral("Current %1").arg(mainBranch);
            sources.prepend(main);
            haveMain = true;
        }
        sources.append(s);
    }
    if (!haveMain) {
        Result<Source> main = resolve(QStringLiteral("main"));
        if (main.ok()) {
            sources.prepend(*main.value);
        }
    }

    const Run worktrees = run({QStringLiteral("worktree"), QStringLiteral("list"), QStringLiteral("--porcelain")}, 10000);
    Source current;
    for (const QString &line : QString::fromUtf8(worktrees.out).split(QLatin1Char('\n'))) {
        if (line.startsWith(QStringLiteral("worktree "))) {
            current = Source();
            current.kind = QStringLiteral("worktree");
            current.worktreePath = QDir::cleanPath(line.mid(9));
            current.ref = current.worktreePath;
        } else if (line.startsWith(QStringLiteral("HEAD "))) {
            current.sha = line.mid(5);
        } else if (line.startsWith(QStringLiteral("branch "))) {
            current.label = line.mid(7).remove(QStringLiteral("refs/heads/"));
        } else if (line.isEmpty() && !current.worktreePath.isEmpty()) {
            // Forge's own build worktrees are not sources.
            if (!current.worktreePath.contains(QStringLiteral("/work/slot-")) && QFileInfo(current.worktreePath).isDir()) {
                const Run status = run({QStringLiteral("status"), QStringLiteral("--porcelain")}, 15000, current.worktreePath);
                for (const QString &entry : QString::fromUtf8(status.out).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                    if (entry.startsWith(QStringLiteral("??"))) {
                        current.untracked += 1;
                    } else {
                        current.dirty = true;
                    }
                }
                if (current.label.isEmpty()) {
                    current.label = QStringLiteral("detached");
                }
                current.label = QStringLiteral("%1 (%2)").arg(QFileInfo(current.worktreePath).fileName(), current.label);
                sources.append(describe(current.sha, current));
            }
            current = Source();
        }
    }
    return sources;
}

Error Git::fetch(int timeoutMs) const
{
    const Run result = run({QStringLiteral("fetch"), QStringLiteral("--prune"), QStringLiteral("--quiet"), m_remote}, timeoutMs);
    return result.ok() ? Error{} : classify(result, QStringLiteral("Fetching %1").arg(m_remote));
}

Result<Source> Git::resolve(const QString &spec, bool allowDirty) const
{
    Source s;
    const int colon = spec.indexOf(QLatin1Char(':'));
    const QString kind = spec == QLatin1String("main") ? QStringLiteral("main") : spec.left(colon);
    const QString value = colon > 0 ? spec.mid(colon + 1).trimmed() : QString();
    s.kind = kind;
    s.ref = value;

    auto revParse = [this](const QString &rev, const QString &directory = {}) {
        return run({QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("--quiet"), rev + QStringLiteral("^{commit}")}, 10000, directory);
    };
    // A ref name that can't smuggle options or revision syntax into git.
    static const QRegularExpression safeRef(QStringLiteral("^[A-Za-z0-9._/-]{1,200}$"));

    if (kind == QLatin1String("main")) {
        const QString branch = defaultBranch();
        s.ref = branch;
        s.label = QStringLiteral("Current %1").arg(branch);
        Run r = revParse(QStringLiteral("refs/remotes/%1/%2").arg(m_remote, branch));
        if (!r.ok()) {
            r = revParse(QStringLiteral("refs/heads/%1").arg(branch));
        }
        if (!r.ok()) {
            return Result<Source>::fail(Errors::notFound, QStringLiteral("There is no %1 branch here.").arg(branch), QStringLiteral("Fetch first."));
        }
        return Result<Source>::ok(describe(QString::fromUtf8(r.out).trimmed(), s));
    }
    if (kind == QLatin1String("branch") || kind == QLatin1String("remote")) {
        if (!safeRef.match(value).hasMatch() || value.startsWith(QLatin1Char('-')) || value.contains(QStringLiteral(".."))) {
            return Result<Source>::fail(Errors::invalidArgument, QStringLiteral("\"%1\" is not a branch name.").arg(value));
        }
        const QString ref = kind == QLatin1String("branch") ? QStringLiteral("refs/heads/") + value
                                                             : QStringLiteral("refs/remotes/%1/%2").arg(m_remote, value);
        Run r = revParse(ref);
        bool remote = kind == QLatin1String("remote");
        if (!r.ok() && !remote) {
            // A branch that was never checked out here (a fresh clone has
            // only main) still exists as the remote's branch.
            r = revParse(QStringLiteral("refs/remotes/%1/%2").arg(m_remote, value));
            remote = r.ok();
        }
        if (!r.ok()) {
            return Result<Source>::fail(Errors::notFound, QStringLiteral("There is no branch %1.").arg(value),
                                        QStringLiteral("Fetch to see new remote branches."));
        }
        if (remote) {
            s.kind = QStringLiteral("remote");
        }
        s.label = remote ? m_remote + QLatin1Char('/') + value : value;
        return Result<Source>::ok(describe(QString::fromUtf8(r.out).trimmed(), s));
    }
    if (kind == QLatin1String("pr")) {
        bool numeric = false;
        const int number = value.toInt(&numeric);
        if (!numeric || number <= 0) {
            return Result<Source>::fail(Errors::invalidArgument, QStringLiteral("\"%1\" is not a pull request number.").arg(value));
        }
        s.prNumber = number;
        s.ref = QString::number(number);
        const QString local = QStringLiteral("refs/forge/pr/%1").arg(number);
        const Run fetched = run({QStringLiteral("fetch"), QStringLiteral("--quiet"), QStringLiteral("--no-tags"), m_remote,
                                 QStringLiteral("+refs/pull/%1/head:%2").arg(number).arg(local)},
                                120000);
        if (!fetched.ok()) {
            // Offline: a PR fetched before can still be built, and says so.
            const Run cached = revParse(local);
            if (!cached.ok()) {
                return Result<Source>::fail(classify(fetched, QStringLiteral("Fetching pull request %1").arg(number)));
            }
            s.summary = QStringLiteral("(offline: the copy fetched earlier)");
        }
        const Run r = revParse(local);
        if (!r.ok()) {
            return Result<Source>::fail(Errors::notFound, QStringLiteral("Pull request %1 was not found.").arg(number));
        }
        // The title, through gh when it is installed and signed in; local
        // work never needs it.
        QProcess gh;
        gh.setWorkingDirectory(m_repository);
        gh.start(QStringLiteral("gh"), {QStringLiteral("pr"), QStringLiteral("view"), QString::number(number), QStringLiteral("--json"),
                                        QStringLiteral("title,author")});
        if (gh.waitForStarted(3000) && gh.waitForFinished(15000) && gh.exitCode() == 0) {
            const QJsonObject pr = QJsonDocument::fromJson(gh.readAllStandardOutput()).object();
            s.prTitle = pr.value(QStringLiteral("title")).toString();
            s.prAuthor = pr.value(QStringLiteral("author")).toObject().value(QStringLiteral("login")).toString();
        }
        s.label = s.prTitle.isEmpty() ? QStringLiteral("PR %1").arg(number) : QStringLiteral("PR %1 · %2").arg(number).arg(s.prTitle);
        if (!s.prTitle.isEmpty()) {
            s.summary = s.prTitle;
        }
        return Result<Source>::ok(describe(QString::fromUtf8(r.out).trimmed(), s));
    }
    if (kind == QLatin1String("commit")) {
        static const QRegularExpression hex(QStringLiteral("^[0-9a-fA-F]{7,64}$"));
        if (!hex.match(value).hasMatch()) {
            return Result<Source>::fail(Errors::invalidArgument, QStringLiteral("\"%1\" is not a commit id.").arg(value));
        }
        const Run r = revParse(value);
        if (!r.ok()) {
            return Result<Source>::fail(Errors::notFound, QStringLiteral("Commit %1 isn't in this checkout.").arg(value), QStringLiteral("Fetch first."));
        }
        s.label = value.left(7);
        return Result<Source>::ok(describe(QString::fromUtf8(r.out).trimmed(), s));
    }
    if (kind == QLatin1String("worktree")) {
        const QString path = QDir::cleanPath(value);
        if (path.isEmpty() || !QDir::isAbsolutePath(path) || !QFileInfo(path).isDir()) {
            return Result<Source>::fail(Errors::notFound, QStringLiteral("The worktree %1 doesn't exist.").arg(value));
        }
        // It must belong to this repository.
        const Run common = run({QStringLiteral("rev-parse"), QStringLiteral("--git-common-dir")}, 10000, path);
        const Run ours = run({QStringLiteral("rev-parse"), QStringLiteral("--git-common-dir")}, 10000);
        auto absoluteCommon = [](const Run &r, const QString &base) {
            return QFileInfo(QDir(base).absoluteFilePath(QString::fromUtf8(r.out).trimmed())).canonicalFilePath();
        };
        if (!common.ok() || absoluteCommon(common, path) != absoluteCommon(ours, m_repository)) {
            return Result<Source>::fail(Errors::invalidArgument, QStringLiteral("%1 is not a worktree of the Archivist checkout.").arg(path));
        }
        s.worktreePath = path;
        s.ref = path;
        const Run head = revParse(QStringLiteral("HEAD"), path);
        if (!head.ok()) {
            return Result<Source>::fail(Errors::sourceError, QStringLiteral("The worktree %1 has no commit.").arg(path));
        }
        const Run branch = run({QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"), QStringLiteral("HEAD")}, 5000, path);
        s.label = QStringLiteral("%1 (%2)").arg(QFileInfo(path).fileName(), QString::fromUtf8(branch.out).trimmed());
        const Run status = run({QStringLiteral("status"), QStringLiteral("--porcelain")}, 20000, path);
        for (const QString &entry : QString::fromUtf8(status.out).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            if (entry.startsWith(QStringLiteral("??"))) {
                s.untracked += 1;
            } else {
                s.dirty = true;
            }
        }
        s = describe(QString::fromUtf8(head.out).trimmed(), s);
        if (s.dirty || s.untracked > 0) {
            if (!allowDirty) {
                return Result<Source>::fail(Errors::conflict, QStringLiteral("%1 has uncommitted changes.").arg(path),
                                            QStringLiteral("Commit them, or build a snapshot of the working tree."));
            }
            // A commit holding the working tree as it is, new files included
            // (not ignored ones), made through a throwaway index: the
            // worktree, its index and its stashes are untouched.
            QTemporaryDir scratch;
            QProcessEnvironment index;
            index.insert(QStringLiteral("GIT_INDEX_FILE"), scratch.filePath(QStringLiteral("index")));
            const QString head = s.sha;
            const bool staged = scratch.isValid() && run({QStringLiteral("read-tree"), head}, 60000, path, index).ok()
                && run({QStringLiteral("add"), QStringLiteral("-A")}, 120000, path, index).ok();
            const Run tree = staged ? run({QStringLiteral("write-tree")}, 60000, path, index) : Run();
            QProcessEnvironment author; // a snapshot needs no one's Git identity
            for (const char *name : {"GIT_AUTHOR_NAME", "GIT_COMMITTER_NAME"}) {
                author.insert(QString::fromLatin1(name), QStringLiteral("Archivist Forge"));
            }
            for (const char *name : {"GIT_AUTHOR_EMAIL", "GIT_COMMITTER_EMAIL"}) {
                author.insert(QString::fromLatin1(name), QStringLiteral("forge@localhost"));
            }
            const Run snapshot = tree.ok() ? run({QStringLiteral("commit-tree"), QString::fromUtf8(tree.out).trimmed(), QStringLiteral("-p"), head,
                                                  QStringLiteral("-m"), QStringLiteral("Forge snapshot of %1").arg(path)}, 30000, path, author)
                                           : Run();
            const QString snapshotSha = QString::fromUtf8(snapshot.out).trimmed();
            if (!snapshot.ok() || snapshotSha.isEmpty()) {
                return Result<Source>::fail(Errors::sourceError, QStringLiteral("Couldn't snapshot the uncommitted changes in %1.").arg(path));
            }
            s.dirty = true;
            s.snapshotSha = snapshotSha;
            // Keep the snapshot reachable so it survives garbage collection.
            run({QStringLiteral("update-ref"), QStringLiteral("refs/forge/snapshots/%1").arg(snapshotSha.left(12)), snapshotSha}, 10000);
        }
        return Result<Source>::ok(s);
    }
    return Result<Source>::fail(Errors::invalidArgument, QStringLiteral("Unknown source \"%1\". Use main, branch:<name>, remote:<name>, pr:<number>, commit:<sha> or worktree:<path>.").arg(spec));
}
} // namespace Forge
