#pragma once

#include "Core/Domains/Lab/lab_dataset.h"

#include <QHash>
#include <QString>
#include <QVariantMap>
#include <functional>
#include <optional>

class CoreDatabase;

// Disposable experiment profiles (LAB.md, "Isolation").
//
// A run builds one snapshot profile from its dataset, through the same Core
// code the app uses: migrations, Libraries (copied out of the dataset so the
// repository is never touched), a scan, scripted embedding vectors with
// semantic search turned on, the dataset's Hats, and its background
// conversations, the ones that belong to other Hats or Agents and hold
// canary text. Each trial then gets a fresh copy of that database with its
// own Agent and chat, so trials never see each other's history and nothing
// a trial writes survives it.
//
// Every profile folder carries HarnessProfile's marker. A folder that looks
// like a real profile is refused, and nothing here reads the person's own
// profile, settings or keys.
namespace Lab::Fixtures
{
struct Snapshot
{
    QString directory;     // marked profile folder
    QString databasePath;  // template database (consolidated, no WAL)
    QString librariesDirectory;
    QHash<QString, QString> libraryIds;      // dataset library id -> Archivist id
    QHash<QString, QString> datasetLibrary;  // Archivist id -> dataset library id
    QHash<QString, QString> hatIds;          // dataset Hat id -> Archivist id
    QString otherAgentId;                    // the Agent of "other" conversations
    // Stands in for the trial's own Agent in background conversations marked
    // agent: subject; each trial's copy hands them to the Agent it creates,
    // so "the same Agent, another conversation" is real.
    QString subjectAgentId;
    // sha256 of what the snapshot holds, by content and dataset ids, never
    // by database ids: the files copied into each Library, the Hats and the
    // background conversations. Two builds of one dataset's snapshot match.
    QString contentHash;
    // A dataset with a timeline: the day replayed to, the timeline's other
    // Agents (timeline id -> Archivist id) and what the replay did
    // (Timeline::replay's report).
    int checkpoint = 0;
    QHash<QString, QString> timelineAgentIds;
    QVariantMap replay;
    QVariantMap describe() const;
};

// Builds the snapshot in `directory` (missing or empty). `models` are the
// {provider: [model ids]} the variants use, registered as discovery would.
// A dataset with a timeline needs `checkpoint`: the snapshot replays the
// timeline up to that day (lab_timeline.h) in place of `conversations`.
// `former` forms a timeline conversation's new memories (empty: the rules).
using Former = std::function<void(CoreDatabase &database, const QString &chatId)>;
[[nodiscard]] std::optional<Snapshot> buildSnapshot(const Dataset &dataset, const QString &directory, const QHash<QString, QStringList> &models,
                                                    QString *error = nullptr, int checkpoint = 0, const Former &former = {});

struct TrialProfile
{
    QString directory;
    QString databasePath;
    QString chatId;
    QString agentId;
    QString hatId;     // Archivist id
    QString libraryId; // Archivist id
    int seededMessages = 0;
};

// A fresh copy of the snapshot in `directory`, with the variant's Agent and
// a chat for the case: its Library, its Hat (or the variant's), its
// conversation seeded as earlier turns. `agentInput` is
// AgentRepository::createAgent's input for the variant.
[[nodiscard]] std::optional<TrialProfile> prepareTrial(const Snapshot &snapshot, const Dataset &dataset, const QString &directory,
                                                       const QVariantMap &testCase, const QVariantMap &agentInput, const QString &hatOverride,
                                                       QString *error = nullptr);

// Removes a trial profile folder (only one prepareTrial made).
void removeTrial(const TrialProfile &profile);
}
