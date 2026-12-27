#pragma once

#include <QProcessEnvironment>

// Source revisions Forge can build (FORGE.md#sources): the current main,
// local and remote branches, pull requests, exact commits and existing
// worktrees. Everything goes through the git command line, so the
// person's existing Git authentication (credential helpers, SSH agents,
// gh) is used as is and nothing new is required for local work.

#include "forge_support.h"

#include <QList>

namespace Forge
{
struct Source
{
    QString kind;          // main | branch | remote | pr | commit | worktree
    QString ref;           // what was asked for: branch name, PR number, sha, path
    QString label;         // human name
    QString sha;           // the exact commit; for a dirty worktree, its HEAD
    QString summary;       // commit subject (or PR title when known)
    QString author;
    QString committedAt;   // ISO
    QString worktreePath;
    bool dirty = false;    // uncommitted tracked changes
    int untracked = 0;     // untracked files (never part of a snapshot)
    QString snapshotSha;   // `git stash create` commit holding the dirty state
    int prNumber = 0;
    QString prTitle;
    QString prAuthor;

    // "pr:218", "branch:feature/x", "main", ...: the stable spelling every
    // interface accepts.
    [[nodiscard]] QString spec() const;
    // The commit that will actually be built (snapshot when dirty).
    [[nodiscard]] QString buildSha() const { return snapshotSha.isEmpty() ? sha : snapshotSha; }
    [[nodiscard]] QJsonObject toJson() const;
    static Source fromJson(const QJsonObject &object);
};

class Git
{
public:
    explicit Git(QString repository, QString remote = QStringLiteral("origin"));

    struct Run
    {
        int exitCode = -1;
        QByteArray out;
        QByteArray err;
        bool timedOut = false;
        [[nodiscard]] bool ok() const { return exitCode == 0 && !timedOut; }
    };
    Run run(const QStringList &args, int timeoutMs = 30000, const QString &workingDirectory = {}, const QProcessEnvironment &extra = {}) const;

    // Is `repository` a git checkout whose tree has frontend/CMakeLists.txt?
    Result<QString> checkRepository() const;
    // The default branch on the remote (origin/HEAD), else "main".
    QString defaultBranch() const;

    // What can be built, from local state only (no network): main, local
    // branches, remote-tracking branches and worktrees.
    QList<Source> list() const;
    // Fetches the remote (prune). Network; classified errors.
    Error fetch(int timeoutMs = 120000) const;
    // Resolves a spec ("main", "branch:x", "remote:x", "pr:12",
    // "commit:abc", "worktree:/path") to an exact commit. PRs are fetched
    // from the remote into refs/forge/pr/<n>. A dirty worktree is snapshot
    // with `git stash create` unless `allowDirty` is false.
    Result<Source> resolve(const QString &spec, bool allowDirty = true) const;

    // Classifies git's error output: auth, offline, not-found, other.
    static Error classify(const Run &run, const QString &what);

    [[nodiscard]] const QString &repository() const { return m_repository; }
    [[nodiscard]] const QString &remote() const { return m_remote; }

private:
    Source describe(const QString &sha, Source base) const;
    QString m_repository;
    QString m_remote;
};
} // namespace Forge
