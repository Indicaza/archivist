#pragma once

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// How an agent's command is started: the environment it gets and the
// isolation around it. See EXECUTION.md.
//
// The environment is rebuilt from an allowlist, never inherited whole: no
// provider keys, tokens or session cookies reach a build an agent started,
// and anything named like a secret is dropped even when allowlisted. A
// command also gets its own throwaway ARCHIVIST_PROFILE_DIR, so running
// Archivist's own tests never touches the person's real profile.
//
// Isolation is what the OS offers:
//   bwrap         Linux (bubblewrap): the filesystem read-only except the
//                 work folder and the job's scratch folder; no network
//                 unless asked; its own process tree
//   sandbox-exec  macOS (Seatbelt): writes only to the work folder and the
//                 scratch folder; no network unless asked
//   none          anything else (Windows, or neither tool works): the
//                 command runs as the person. Only known build and test
//                 programs may run then, and every result says so.
// A Git worktree is never counted as isolation: it separates source, not
// privileges.
namespace CommandSandbox
{
struct Isolation
{
    QString mechanism; // bwrap | sandbox-exec | none
    // Plain words for the person and the model.
    QString description;
    [[nodiscard]] bool isolated() const
    {
        return mechanism != QStringLiteral("none");
    }
    [[nodiscard]] QVariantMap toMap() const;
};

// What this machine offers, probed once (bwrap must actually start: some
// containers forbid user namespaces). ARCHIVIST_COMMAND_ISOLATION=none
// forces none, for testing the fallback.
[[nodiscard]] Isolation available();

// The allowlisted environment for a command: `base` filtered, plus
// HOME/TMPDIR inside `scratch`, a fresh ARCHIVIST_PROFILE_DIR, CI=1,
// NO_COLOR=1, GIT_TERMINAL_PROMPT=0 and TERM=dumb.
[[nodiscard]] QProcessEnvironment environment(const QProcessEnvironment &base, const QString &scratch);
// True for a variable name that must never be passed on.
[[nodiscard]] bool looksSecret(const QString &name);

struct Launch
{
    QString program;
    QStringList arguments;
};
// `argv` wrapped in the isolation: writable `workRoot` and `scratch`,
// everything else read-only, network only when `network`.
[[nodiscard]] Launch wrap(const Isolation &isolation, const QStringList &argv, const QString &workRoot, const QString &scratch, bool network);

// Programs allowed when there is no isolation: build tools, test runners
// and interpreters of the project's own scripts. Matched on the file name
// without extension, case-insensitively.
[[nodiscard]] bool allowedWithoutIsolation(const QString &program);
}
