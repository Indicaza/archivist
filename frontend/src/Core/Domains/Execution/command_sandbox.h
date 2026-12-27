#pragma once

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QList>
#include <QVariantMap>

#include <optional>

// How an agent's command is started: the environment it gets and the
// isolation around it. See EXECUTION.md.
//
// The environment is rebuilt from an allowlist, never inherited whole: no
// provider keys, tokens or session cookies reach a build an agent started,
// and anything named like a secret is dropped even when allowlisted. A
// command also gets its own throwaway ARCHIVIST_PROFILE_DIR, so running
// Archivist's own tests never touches the person's real profile.
//
// Isolation is what the OS offers (EXECUTION.md has the full table):
//   bwrap         Linux (bubblewrap): writes only to the work folder and the
//                 job's scratch folder; the person's home folder, the
//                 Archivist profile and other Libraries hidden, except the
//                 toolchain the environment names (a protected folder inside
//                 the work folder or a toolchain folder stays hidden: see
//                 rules()); the work folder's .git
//                 read-only; no network unless authorized; its own process
//                 tree
//   sandbox-exec  macOS (Seatbelt): the same reads, writes and network
//                 rules; the process tree is stopped by process group
//   none          anything else (Windows, or neither tool works): the
//                 command runs as the person, with their files and network.
//                 It runs only for an Agent the person allowed to run
//                 without a sandbox, and only known build and test programs
//                 (which can still run any code the project holds).
// A Git worktree is never counted as isolation: it separates source, not
// privileges.
//
// The model asks; the application decides. A command's network request is
// only a request: decide() grants it only when the person authorized the
// network for this Agent, and records both. No backend is ever chosen
// silently in place of a stronger one: when the sandbox is missing, the
// command is refused unless the person allowed running without one.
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

// What the person allowed this Agent (AgentPolicy code.network and
// code.unsandboxed), as the tool context carries it. Never the model's input.
struct Authorization
{
    bool network = false;
    bool withoutSandbox = false;
    // False for a delegated task outside its own worktree: it changes
    // files only there, so its work folder is read-only.
    bool workWritable = true;
};

// The application's decision for one command: what was requested, what was
// authorized, and what is actually enforced. Recorded with the job.
struct Policy
{
    QString mechanism;
    bool networkRequested = false;
    bool networkAuthorized = false;
    bool withoutSandboxAuthorized = false;
    bool workWritable = true;
    // True only when the network is open to the command: authorized and
    // requested, or no sandbox can close it.
    bool networkOpen = false;
    // blocked | allowed | not-blocked (no sandbox can enforce offline)
    QString network;
    // Plain words for each guarantee, and what isn't guaranteed.
    QString reads;
    QString writes;
    QString processes;
    QStringList limitations;
    [[nodiscard]] QVariantMap toMap() const;
};

struct Decision
{
    std::optional<Policy> policy;
    // When refused: NETWORK_NOT_AUTHORIZED or SANDBOX_UNAVAILABLE.
    QString code;
    QString message;
};
[[nodiscard]] Decision decide(const Isolation &isolation, bool networkRequested, const Authorization &authorization);

struct Confinement
{
    QString workRoot;
    QString scratch;
    bool network = false;
    // False: the work folder is mounted read-only (scratch stays writable).
    bool workWritable = true;
    // Folders the command must not read: the person's home folder, the
    // Archivist profile, other Libraries. Each keeps its own entry, even
    // inside another: the work folder or a toolchain folder can reopen the
    // folder around it, never one inside it.
    QStringList hidden;
    // Folders inside a hidden one that stay readable (the toolchain:
    // PATH entries, CMAKE_PREFIX_PATH, CARGO_HOME, ...).
    QStringList readable;
};

// The resolved file policy, one rule per folder, in the order both
// sandboxes apply it: by depth, so a folder's rule overrides its parent's
// whichever grants more. The work folder (read-only when workWritable is
// false), scratch, the toolchain folders, the work folder's .git
// (read-only) and every hidden folder each get a rule; a rule that changes
// nothing is left out. `emptied` adds folders the sandbox empties anyway
// (bwrap's /tmp). Everything without a rule is read-only.
enum class Access
{
    Hidden,
    ReadOnly,
    ReadWrite,
};
struct Rule
{
    QString path;
    Access access = Access::ReadOnly;
    // work | scratch | toolchain | git | protected | emptied
    QString reason;
};
[[nodiscard]] QList<Rule> rules(const Confinement &confinement, const QStringList &emptied = {});
// What `rules` give `path` (canonical when absolute): the last rule that
// holds it.
[[nodiscard]] Access accessOf(const QList<Rule> &rules, const QString &path);
[[nodiscard]] QString accessName(Access access);
// The default hidden and readable folders for `environment` (the
// command's environment) and the person's home and profile folders.
[[nodiscard]] Confinement confinement(const QString &workRoot, const QString &scratch, bool network, const QStringList &hidden,
                                      const QProcessEnvironment &environment);

struct Launch
{
    QString program;
    QStringList arguments;
};
// `argv` wrapped in the isolation.
[[nodiscard]] Launch wrap(const Isolation &isolation, const QStringList &argv, const Confinement &confinement);

// Programs allowed when there is no isolation: build tools, test runners
// and interpreters of the project's own scripts. Matched on the file name
// without extension, case-insensitively.
[[nodiscard]] bool allowedWithoutIsolation(const QString &program);
}
