#pragma once

// Forge's durable records (FORGE.md#records): settings, installations, the
// Stable channel pointer and its history, operations and approvals. Each is
// one JSON file written atomically; every read validates what it loads and
// reports damage instead of guessing.

#include "forge_support.h"

#include <QJsonArray>
#include <QList>

namespace Forge
{
inline const QString channelStable = QStringLiteral("stable");
inline const QString channelPreview = QStringLiteral("preview");
inline const QString channelExperimental = QStringLiteral("experimental");
[[nodiscard]] bool validChannel(const QString &channel);

struct Settings
{
    QString repository;           // the development checkout Forge builds from
    QString remote = QStringLiteral("origin");
    QString stableProfileMode = QStringLiteral("system"); // or "directory"
    QString stableProfilePath;    // when "directory"
    int buildParallelism = 0;     // 0 = automatic (cores - 2, at least 1)
    int concurrentBuilds = 1;
    int keepWorkSlots = 3;
    int keepExperimental = 6;     // ready Experimental builds kept by cleanup
    // Values passed to builds although the environment is scrubbed
    // (ARCHIVIST_QT_PREFIX, CMAKE_TOOLCHAIN_FILE, ...).
    QJsonObject buildEnvironment;
    bool desktopShortcut = true;

    [[nodiscard]] QJsonObject toJson() const;
    static Settings fromJson(const QJsonObject &object);
    [[nodiscard]] int effectiveParallelism() const;
};
Result<Settings> loadSettings(const Home &home);
bool saveSettings(const Home &home, const Settings &settings, QString *error = nullptr);

// One installed build. The artifact lives in installs/<id>/app and never
// changes after it is installed; manifest.json beside it records how it
// was made, and archivist-installation.json tells the app which profile is
// its own.
struct Installation
{
    QString id;
    QString channel;
    QString label;            // human name: "main", "PR 218", "agent/perf-a"
    QString createdAt;
    QString state = QStringLiteral("ready"); // ready | broken
    QString brokenReason;
    QString buildOperation;
    QString promotedFrom;     // the candidate a Stable installation was copied from
    QString profileMode;      // system | directory
    QString profilePath;
    QString executable;       // relative to the installation folder
    QString artifactSha256;
    qint64 artifactBytes = 0;
    QString manifestSha256;
    QString lastLaunchAt;
    QString latestVerification;
    QString verificationStatus; // "" | passed | failed | running
    QString verifiedArtifactSha256;
    bool pinned = false;      // protected from cleanup by the person
    QJsonObject source;       // summary copied from the manifest
    int latestSchema = 0;

    [[nodiscard]] QJsonObject toJson() const;
    static Result<Installation> fromJson(const QJsonObject &object);
    [[nodiscard]] QString root(const Home &home) const;
    [[nodiscard]] QString executablePath(const Home &home) const;
    [[nodiscard]] QString profileDirectory(const Home &home) const;
};

class Registry
{
public:
    explicit Registry(Home home);
    [[nodiscard]] const Home &home() const { return m_home; }

    // Every installation record; damaged ones come back in `damaged`.
    QList<Installation> installations(QStringList *damaged = nullptr) const;
    Result<Installation> installation(const QString &id) const;
    bool save(const Installation &installation, QString *error = nullptr) const;
    bool forget(const QString &id, QString *error = nullptr) const;

    struct StableHistoryEntry
    {
        QString installation;
        QString activatedAt;
        QString operation;
        QString backup;       // recovery backup taken before it was replaced
    };
    struct Channels
    {
        QString stable;       // current Stable installation, may be empty
        QString lastKnownGood;
        QList<StableHistoryEntry> history; // newest first
    };
    Result<Channels> channels() const;
    bool saveChannels(const Channels &channels, QString *error = nullptr) const;

private:
    Home m_home;
};

// ---- Operations -----------------------------------------------------------

inline const QString opQueued = QStringLiteral("queued");
inline const QString opRunning = QStringLiteral("running");
inline const QString opSucceeded = QStringLiteral("succeeded");
inline const QString opFailed = QStringLiteral("failed");
inline const QString opCancelled = QStringLiteral("cancelled");
inline const QString opInterrupted = QStringLiteral("interrupted");
[[nodiscard]] bool operationFinished(const QString &state);

struct Actor
{
    QString kind = QStringLiteral("human"); // human | agent
    QString name;
    [[nodiscard]] bool agent() const { return kind == QLatin1String("agent"); }
    [[nodiscard]] QJsonObject toJson() const { return {{QStringLiteral("kind"), kind}, {QStringLiteral("name"), name}}; }
    static Actor fromJson(const QJsonObject &object);
};

struct Stage
{
    QString id;
    QString label;
    QString state = QStringLiteral("pending"); // pending | running | done | failed | skipped | cancelled
    QString startedAt;
    QString endedAt;
    QString detail;
    int done = -1;  // real progress when the tool reports it ([n/m] from Ninja)
    int total = -1;
};

struct Operation
{
    QString id;
    QString kind;      // build | verify | promote | rollback | recover | cleanup | import
    QString state = opQueued;
    Actor actor;
    QJsonObject request;
    QList<Stage> stages;
    QString createdAt;
    QString startedAt;
    QString endedAt;
    qint64 workerPid = 0;
    QString installation; // the installation it made or acted on
    QJsonObject result;
    Error error;
    QString summary;      // one line for lists

    [[nodiscard]] QJsonObject toJson() const;
    static Result<Operation> fromJson(const QJsonObject &object);
    [[nodiscard]] Stage *stage(const QString &id);
    [[nodiscard]] qint64 elapsedMs() const;
};

class Operations
{
public:
    explicit Operations(Home home);
    [[nodiscard]] QString folder(const QString &id) const;
    [[nodiscard]] QString logFile(const QString &id) const { return folder(id) + QStringLiteral("/log.txt"); }

    Result<Operation> create(const QString &kind, const Actor &actor, const QJsonObject &request, const QList<Stage> &stages);
    Result<Operation> load(const QString &id) const;
    bool save(const Operation &operation, QString *error = nullptr) const;
    // Newest first; `limit` 0 = all.
    QList<Operation> list(int limit = 0, bool includeUnresolved = false) const;

    // Cancellation is a file the worker polls, so any process can ask.
    bool requestCancel(const QString &id) const;
    [[nodiscard]] bool cancelRequested(const QString &id) const;

    // An operation marked running whose worker has exited is interrupted:
    // records it so and returns true. Workers call nothing here.
    bool settleIfStale(Operation &operation) const;

private:
    Home m_home;
};

// ---- Approvals -------------------------------------------------------------

// A consequential operation an agent asked for, or a human approval a person
// gave. Agents can create requests; only a person can approve one
// (FORGE.md#trust-boundaries).
struct Approval
{
    QString id;
    QString kind;        // promote | rollback | recover | import
    QString state = QStringLiteral("pending"); // pending | approved | rejected | used | expired
    QJsonObject request; // exactly what will run
    Actor requestedBy;
    QString requestedAt;
    QString decidedAt;
    QString decidedBy;
    QString reason;
    QString operation;   // the operation it started

    [[nodiscard]] QJsonObject toJson() const;
    static Result<Approval> fromJson(const QJsonObject &object);
};

class Approvals
{
public:
    explicit Approvals(Home home);
    Result<Approval> create(const QString &kind, const QJsonObject &request, const Actor &actor, const QString &reason);
    Result<Approval> load(const QString &id) const;
    bool save(const Approval &approval, QString *error = nullptr) const;
    QList<Approval> list() const;

private:
    Home m_home;
};
} // namespace Forge
