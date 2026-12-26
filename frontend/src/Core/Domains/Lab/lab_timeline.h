#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <functional>

class CoreDatabase;

// A dataset's timeline (LAB.md, "Longitudinal simulation"): months of
// someone using Archivist, replayed day by day through the code the app
// runs, so the profile at a checkpoint holds what Archivist would know then.
//
//   schema: archivist.lab-timeline     schemaVersion: 1
//   days: 180                          length of the simulation
//   checkpoints: [45, 120, 180]        days a case may be asked on
//   agents: [{id, name}]               Agents besides the subject
//   noise: {seed, perDay}              filler conversations, generated
//   events: [{day, ...}]               in order; one of:
//     conversation: <id>, library, hat, agent (subject | an agent id), messages [{role, content}]
//     continue: <conversation id>, messages        later turns of one conversation
//     remembering: off | on                         the person's switch (a pause)
//     includePause: <day it started>                the person includes a paused period
//     forget: <text>                                the person forgets one card: the newest current fact containing it (a summary if no fact does)
//     archive: <text>                               the person archives one card, chosen the same way
//     forgetAll: <text>                             bulk: every memory containing it, whatever its kind or state
//     remember: {content, subject, library, hat, agent}  a memory the person types (personal allowed)
//     reindex: true                                 every conversation read again from the start
//     maintenance: true                             Memory::upgrade, as at start
//     lateFormation: {conversation, messages, forget}  new messages are read, the person forgets
//                                                   a card before the answer lands, then it lands
//     correct: {match, content}                     the person corrects a current memory
//     deleteConversation: <conversation id>         the person deletes a conversation
//     file: {library, path, content}                a Library file written or changed
//
// Day d is replayed at (checkpoint - d + 1) days before now, message n of a
// day n seconds later: a checkpoint's profile reads as if its day were
// yesterday. Memory formation runs after each conversation event, as it
// does after each reply in the app; nothing a case asks is formed on purpose.
namespace Lab::Timeline
{
inline const QString schema = QStringLiteral("archivist.lab-timeline");
inline constexpr int schemaVersion = 1;

// Checks a timeline against the dataset's Libraries and Hats. Each problem
// on its own line in `problems`.
void validate(const QVariantMap &timeline, const QStringList &libraries, const QStringList &hats, QStringList *problems);

struct Context
{
    QHash<QString, QString> libraryIds;   // dataset id -> Archivist id
    QHash<QString, QString> libraryRoots; // dataset id -> folder on disk (the profile's copy)
    QHash<QString, QString> hatIds;       // dataset id -> Archivist id
    QString subjectAgentId;
    QHash<QString, QString> agentIds;     // timeline agent id -> Archivist id
    // Called after a file event changed a Library's folder.
    std::function<void(const QString &libraryId)> rescan;
    // Forms memories from a conversation's new messages; empty: the static
    // rules (Memory::formFromChat). A model strategy goes through the same
    // Memory::collect and Memory::store.
    std::function<void(const QString &chatId)> form;
};

// Replays every event up to and including `checkpoint` into `database`.
// -> {checkpoint, events, conversations, messages, noiseConversations,
//     forgotten, archived, typed, reindexes, lateAnswers, corrected, deleted,
//     pauses, files, problems[]}
// A problem (a forget that matched nothing, a correction with no current
// memory) is recorded, not thrown: it is a finding about the system.
[[nodiscard]] QVariantMap replay(CoreDatabase &database, const QVariantMap &timeline, int checkpoint, const Context &context);

// The ISO time of message `sequence` on `day` for a profile at `checkpoint`.
[[nodiscard]] QString timeOf(int day, int sequence, int checkpoint);
}
