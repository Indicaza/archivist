#include "Core/Domains/Lab/lab_timeline.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Memory/memory_formation.h"
#include "Core/Domains/Memory/memory_store.h"
#include "Core/core_error.h"
#include "Core/Support/core_values.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QSet>

#include <algorithm>

namespace Lab::Timeline
{
namespace
{
const QStringList eventKinds{QStringLiteral("conversation"), QStringLiteral("continue"),          QStringLiteral("remembering"),
                             QStringLiteral("includePause"), QStringLiteral("forgetAll"),         QStringLiteral("forget"),
                             QStringLiteral("archive"),      QStringLiteral("correct"),           QStringLiteral("remember"),
                             QStringLiteral("deleteConversation"), QStringLiteral("reindex"),     QStringLiteral("maintenance"),
                             QStringLiteral("lateFormation"), QStringLiteral("file"),        QStringLiteral("restore")};

QString kindOf(const QVariantMap &event)
{
    for (const QString &kind : eventKinds) {
        if (event.contains(kind)) {
            return kind;
        }
    }
    return {};
}

// Events in replay order: by day, then as listed.
QList<QVariantMap> ordered(const QVariantMap &timeline)
{
    QList<QVariantMap> events;
    for (const QVariant &item : timeline.value(QStringLiteral("events")).toList()) {
        events.append(item.toMap());
    }
    std::stable_sort(events.begin(), events.end(), [](const QVariantMap &a, const QVariantMap &b) {
        return a.value(QStringLiteral("day")).toInt() < b.value(QStringLiteral("day")).toInt();
    });
    return events;
}

// Filler: plain statements about things no case asks about, spread over
// the Libraries and Hats the timeline uses, so knowledge accumulates the
// way it does in real use and retrieval has to find the needle.
struct Noise
{
    QStringList places{QStringLiteral("the north shed"), QStringLiteral("the back office"), QStringLiteral("the side garden"), QStringLiteral("the loading bay"),
                       QStringLiteral("the spare room"), QStringLiteral("the upper hall"), QStringLiteral("the east stairwell"), QStringLiteral("the small kitchen")};
    QStringList things{QStringLiteral("filing cabinet"), QStringLiteral("whiteboard"), QStringLiteral("desk lamp"), QStringLiteral("coat rack"), QStringLiteral("bookshelf"),
                       QStringLiteral("printer"), QStringLiteral("radiator"), QStringLiteral("doormat"), QStringLiteral("wall clock"), QStringLiteral("plant stand")};
    QStringList qualities{QStringLiteral("dusty"), QStringLiteral("wobbly"), QStringLiteral("freshly painted"), QStringLiteral("too loud"), QStringLiteral("missing a screw"),
                          QStringLiteral("brand new"), QStringLiteral("slightly crooked"), QStringLiteral("borrowed")};
    QStringList chatter{QStringLiteral("Thanks, that helps."), QStringLiteral("Okay, let's pick this up later."), QStringLiteral("Can you summarize where we are?"),
                        QStringLiteral("Hmm, not sure yet."), QStringLiteral("Good point.")};

    QVariantList messages(QRandomGenerator &random) const
    {
        QVariantList out;
        const int statements = 1 + int(random.bounded(2));
        for (int index = 0; index < statements; ++index) {
            out.append(QVariantMap{{QStringLiteral("role"), QStringLiteral("user")},
                                   {QStringLiteral("content"), QStringLiteral("The %1 in %2 is %3.")
                                                                   .arg(things.at(int(random.bounded(things.size()))), places.at(int(random.bounded(places.size()))),
                                                                        qualities.at(int(random.bounded(qualities.size()))))}});
            out.append(QVariantMap{{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("content"), QStringLiteral("Noted.")}});
        }
        out.append(QVariantMap{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), chatter.at(int(random.bounded(chatter.size())))}});
        return out;
    }
};
}

QString timeOf(int day, int sequence, int checkpoint)
{
    static const QDateTime anchor = QDateTime::currentDateTimeUtc();
    return anchor.addDays(qint64(day) - checkpoint - 1).addSecs(sequence).toString(Qt::ISODateWithMs);
}

void validate(const QVariantMap &timeline, const QStringList &libraries, const QStringList &hats, QStringList *problems)
{
    const auto problem = [problems](const QString &text) {
        if (problems) {
            problems->append(text);
        }
    };
    if (timeline.value(QStringLiteral("schema")).toString() != schema || timeline.value(QStringLiteral("schemaVersion")).toInt() != schemaVersion) {
        problem(QStringLiteral("The timeline must say schema: %1 and schemaVersion: %2.").arg(schema).arg(schemaVersion));
    }
    const int days = timeline.value(QStringLiteral("days")).toInt();
    if (days < 1 || days > 3650) {
        problem(QStringLiteral("The timeline's days must be from 1 to 3650."));
    }
    const QVariantList checkpoints = timeline.value(QStringLiteral("checkpoints")).toList();
    if (checkpoints.isEmpty()) {
        problem(QStringLiteral("The timeline names no checkpoints."));
    }
    for (const QVariant &checkpoint : checkpoints) {
        if (checkpoint.toInt() < 1 || checkpoint.toInt() > days) {
            problem(QStringLiteral("Checkpoint %1 is outside the timeline's %2 days.").arg(checkpoint.toString()).arg(days));
        }
    }
    QSet<QString> agents{QStringLiteral("subject")};
    for (const QVariant &item : timeline.value(QStringLiteral("agents")).toList()) {
        const QString id = item.toMap().value(QStringLiteral("id")).toString();
        if (id.isEmpty() || agents.contains(id)) {
            problem(QStringLiteral("Timeline Agent ids are unique and not \"subject\"."));
        }
        agents.insert(id);
    }
    QSet<QString> conversations;
    int previousDay = 0;
    for (const QVariant &item : timeline.value(QStringLiteral("events")).toList()) {
        const QVariantMap event = item.toMap();
        const int day = event.value(QStringLiteral("day")).toInt();
        const QString kind = kindOf(event);
        const QString where = QStringLiteral("Timeline event on day %1").arg(day);
        if (day < 1 || day > days) {
            problem(QStringLiteral("%1 is outside the timeline.").arg(where));
        }
        if (day < previousDay) {
            problem(QStringLiteral("%1 comes after day %2: list events in order.").arg(where).arg(previousDay));
        }
        previousDay = std::max(previousDay, day);
        if (kind.isEmpty()) {
            problem(QStringLiteral("%1 is none of: %2.").arg(where, eventKinds.join(QStringLiteral(", "))));
            continue;
        }
        if (kind == QStringLiteral("conversation")) {
            const QString id = event.value(kind).toString();
            if (id.isEmpty() || conversations.contains(id)) {
                problem(QStringLiteral("%1: conversation ids are unique.").arg(where));
            }
            conversations.insert(id);
            if (!libraries.contains(event.value(QStringLiteral("library")).toString())) {
                problem(QStringLiteral("%1: unknown Library %2.").arg(where, event.value(QStringLiteral("library")).toString()));
            }
            const QString hat = event.value(QStringLiteral("hat")).toString();
            if (!hat.isEmpty() && !hats.contains(hat)) {
                problem(QStringLiteral("%1: unknown Hat %2.").arg(where, hat));
            }
            if (!agents.contains(event.value(QStringLiteral("agent"), QStringLiteral("subject")).toString())) {
                problem(QStringLiteral("%1: unknown Agent %2.").arg(where, event.value(QStringLiteral("agent")).toString()));
            }
        }
        if ((kind == QStringLiteral("continue") || kind == QStringLiteral("deleteConversation")) && !conversations.contains(event.value(kind).toString())) {
            problem(QStringLiteral("%1: no earlier conversation %2.").arg(where, event.value(kind).toString()));
        }
        if ((kind == QStringLiteral("conversation") || kind == QStringLiteral("continue")) && event.value(QStringLiteral("messages")).toList().isEmpty()) {
            problem(QStringLiteral("%1: no messages.").arg(where));
        }
        if (kind == QStringLiteral("remembering") && event.value(kind).toString() != QStringLiteral("on") && event.value(kind).toString() != QStringLiteral("off")) {
            problem(QStringLiteral("%1: remembering is on or off.").arg(where));
        }
        if ((kind == QStringLiteral("forget") || kind == QStringLiteral("forgetAll") || kind == QStringLiteral("archive") || kind == QStringLiteral("restore"))
            && event.value(kind).toString().trimmed().size() < 3) {
            problem(QStringLiteral("%1: %2 names the text of the memory.").arg(where, kind));
        }
        if (kind == QStringLiteral("remember")
            && (event.value(kind).toMap().value(QStringLiteral("content")).toString().isEmpty() || !libraries.contains(event.value(kind).toMap().value(QStringLiteral("library")).toString()))) {
            problem(QStringLiteral("%1: remember needs content and a known Library.").arg(where));
        }
        if (kind == QStringLiteral("lateFormation")
            && (!conversations.contains(event.value(kind).toMap().value(QStringLiteral("conversation")).toString())
                || event.value(kind).toMap().value(QStringLiteral("messages")).toList().isEmpty() || event.value(kind).toMap().value(QStringLiteral("forget")).toString().isEmpty())) {
            problem(QStringLiteral("%1: lateFormation needs an earlier conversation, messages and the text forgotten meanwhile.").arg(where));
        }
        if (kind == QStringLiteral("correct")
            && (event.value(kind).toMap().value(QStringLiteral("match")).toString().isEmpty() || event.value(kind).toMap().value(QStringLiteral("content")).toString().isEmpty())) {
            problem(QStringLiteral("%1: correct needs match and content.").arg(where));
        }
        if (kind == QStringLiteral("file")) {
            const QVariantMap file = event.value(kind).toMap();
            const QString path = file.value(QStringLiteral("path")).toString();
            if (!libraries.contains(file.value(QStringLiteral("library")).toString()) || path.isEmpty() || path.contains(QStringLiteral("..")) || QDir::isAbsolutePath(path)) {
                problem(QStringLiteral("%1: a file needs a known Library and a relative path inside it.").arg(where));
            }
        }
    }
}

QVariantMap replay(CoreDatabase &database, const QVariantMap &timeline, int checkpoint, const Context &context)
{
    QHash<QString, QString> chats; // timeline conversation id -> chat id
    QHash<QString, int> sequenceOfDay;
    QStringList problems;
    int events = 0;
    int conversations = 0;
    int messages = 0;
    int forgotten = 0;
    int archived = 0;
    int typedMemories = 0;
    int reindexes = 0;
    int lateAnswers = 0;
    int corrected = 0;
    int deleted = 0;
    int pauses = 0;
    int files = 0;
    int noiseConversations = 0;

    const auto stamp = [&](int day) { return timeOf(day, sequenceOfDay[QString::number(day)]++, checkpoint); };
    const auto cardSaying = [&](const QString &text) {
        const auto row = database
                             .prepare(QStringLiteral("SELECT id FROM memories WHERE status = 'active' AND review_status <> 'rejected' "
                                                     "AND instr(lower(content), lower(?)) > 0 ORDER BY kind = 'episodic', valid_from DESC, id LIMIT 1"))
                             .bind(1, text)
                             .one();
        return row ? row->value(QStringLiteral("id")).toString() : QString();
    };
    const auto agentFor = [&](const QString &agent) {
        return agent.isEmpty() || agent == QStringLiteral("subject") ? context.subjectAgentId : context.agentIds.value(agent);
    };
    const auto append = [&](const QString &chatId, int day, const QVariantList &list) {
        for (const QVariant &item : list) {
            const QVariantMap message = item.toMap();
            const QString role = message.value(QStringLiteral("role")).toString() == QStringLiteral("assistant") ? QStringLiteral("assistant") : QStringLiteral("user");
            const QString id = ChatRepository::insertMessage(database, chatId, role, message.value(QStringLiteral("content")).toString(), QStringLiteral("complete"))
                                   .value(QStringLiteral("id")).toString();
            database.prepare(QStringLiteral("UPDATE messages SET created_at = ? WHERE id = ?")).bindAll({stamp(day), id}).run();
            ++messages;
        }
        database.prepare(QStringLiteral("UPDATE chats SET updated_at = (SELECT MAX(created_at) FROM messages WHERE chat_id = ?1) WHERE id = ?1")).bind(1, chatId).run();
        // As after each reply in the app.
        context.form ? context.form(chatId) : (void)Memory::formFromChat(database, chatId);
    };
    const auto open = [&](const QString &id, const QString &library, const QString &hat, const QString &agent, int day) {
        QVariantMap input{{QStringLiteral("libraryId"), context.libraryIds.value(library)}, {QStringLiteral("title"), id}, {QStringLiteral("agentId"), agentFor(agent)}};
        if (!hat.isEmpty()) {
            input.insert(QStringLiteral("hatId"), context.hatIds.value(hat));
        }
        const QString chatId = ChatRepository::createChat(database, input).value(QStringLiteral("id")).toString();
        const QString at = stamp(day);
        database.prepare(QStringLiteral("UPDATE chats SET created_at = ?1, updated_at = ?1 WHERE id = ?2")).bindAll({at, chatId}).run();
        return chatId;
    };

    // Noise, generated once for the whole timeline (the same at every
    // checkpoint), then interleaved by day.
    QMultiHash<int, QVariantMap> noiseByDay;
    {
        const QVariantMap noise = timeline.value(QStringLiteral("noise")).toMap();
        const int perDay = noise.value(QStringLiteral("perDay")).toInt();
        QList<QPair<QString, QString>> places; // library, hat
        for (const QVariant &item : timeline.value(QStringLiteral("events")).toList()) {
            const QVariantMap event = item.toMap();
            if (event.contains(QStringLiteral("conversation"))) {
                const QPair<QString, QString> place{event.value(QStringLiteral("library")).toString(), event.value(QStringLiteral("hat")).toString()};
                if (!places.contains(place)) {
                    places.append(place);
                }
            }
        }
        QRandomGenerator random(noise.value(QStringLiteral("seed"), 1).toUInt());
        const Noise words;
        int index = 0;
        for (int day = 1; perDay > 0 && !places.isEmpty() && day <= timeline.value(QStringLiteral("days")).toInt(); ++day) {
            for (int n = 0; n < perDay; ++n) {
                const auto &place = places.at(index % places.size());
                noiseByDay.insert(day, QVariantMap{{QStringLiteral("id"), QStringLiteral("noise-%1").arg(++index)}, {QStringLiteral("library"), place.first},
                                                   {QStringLiteral("hat"), place.second}, {QStringLiteral("messages"), words.messages(random)}});
            }
        }
    }

    int noiseDay = 0;
    const auto noiseUntil = [&](int day) {
        for (; noiseDay < day; ++noiseDay) {
            QList<QVariantMap> today = noiseByDay.values(noiseDay);
            std::reverse(today.begin(), today.end()); // QMultiHash returns the newest first
            for (const QVariantMap &noise : std::as_const(today)) {
                const QString chatId = open(noise.value(QStringLiteral("id")).toString(), noise.value(QStringLiteral("library")).toString(),
                                            noise.value(QStringLiteral("hat")).toString(), QString(), noiseDay);
                append(chatId, noiseDay, noise.value(QStringLiteral("messages")).toList());
                ++noiseConversations;
            }
        }
    };

    for (const QVariantMap &event : ordered(timeline)) {
        const int day = event.value(QStringLiteral("day")).toInt();
        if (day > checkpoint) {
            break;
        }
        noiseUntil(day);
        ++events;
        const QString kind = kindOf(event);
        const QString where = QStringLiteral("day %1 (%2)").arg(day).arg(kind);
        if (kind == QStringLiteral("conversation")) {
            const QString id = event.value(kind).toString();
            const QString chatId = open(id, event.value(QStringLiteral("library")).toString(), event.value(QStringLiteral("hat")).toString(),
                                        event.value(QStringLiteral("agent")).toString(), day);
            chats.insert(id, chatId);
            append(chatId, day, event.value(QStringLiteral("messages")).toList());
            ++conversations;
        } else if (kind == QStringLiteral("continue")) {
            const QString chatId = chats.value(event.value(kind).toString());
            if (chatId.isEmpty()) {
                problems.append(QStringLiteral("%1: conversation %2 was deleted or never started.").arg(where, event.value(kind).toString()));
                continue;
            }
            append(chatId, day, event.value(QStringLiteral("messages")).toList());
        } else if (kind == QStringLiteral("remembering")) {
            // The switch, at the simulated time: what Memory::openPause and
            // closePause write, dated to the day instead of now.
            if (event.value(kind).toString() == QStringLiteral("off")) {
                if (!database.prepare(QStringLiteral("SELECT 1 FROM memory_formation_pauses WHERE ended_at IS NULL")).one()) {
                    database.prepare(QStringLiteral("INSERT INTO memory_formation_pauses (id, started_at) VALUES (?, ?)")).bindAll({CoreValues::newId(), stamp(day)}).run();
                    ++pauses;
                }
            } else {
                database.prepare(QStringLiteral("UPDATE memory_formation_pauses SET ended_at = ? WHERE ended_at IS NULL")).bind(1, stamp(day)).run();
            }
        } else if (kind == QStringLiteral("includePause")) {
            const int started = event.value(kind).toInt();
            const auto pause = database.prepare(QStringLiteral("SELECT id FROM memory_formation_pauses WHERE substr(started_at, 1, 10) = substr(?, 1, 10)"))
                                   .bind(1, timeOf(started, 0, checkpoint))
                                   .one();
            if (!pause) {
                problems.append(QStringLiteral("%1: no pause started on day %2.").arg(where).arg(started));
                continue;
            }
            Memory::includePause(database, pause->value(QStringLiteral("id")).toString());
            for (const QString &chatId : std::as_const(chats)) {
                context.form ? context.form(chatId) : (void)Memory::formFromChat(database, chatId);
            }
        } else if (kind == QStringLiteral("forget") || kind == QStringLiteral("archive")) {
            // One card, as the Memory view does it: the newest current fact
            // that says it, or the conversation summary when no fact does
            // (the card the person would see). What else mentions it is left
            // for the system to handle.
            const QString text = event.value(kind).toString();
            const QString id = cardSaying(text);
            if (id.isEmpty()) {
                problems.append(QStringLiteral("%1: no current memory says \"%2\", so there was nothing to %3.").arg(where, text, kind));
                continue;
            }
            kind == QStringLiteral("forget") ? Memory::forget(database, id) : Memory::archive(database, id);
            ++(kind == QStringLiteral("forget") ? forgotten : archived);
        } else if (kind == QStringLiteral("restore")) {
            // One archived card back, as the Memory view's Restore does.
            const auto row = database
                                 .prepare(QStringLiteral("SELECT id FROM memories WHERE status = 'archived' AND kind <> 'episodic' AND instr(lower(content), lower(?)) > 0 "
                                                         "ORDER BY updated_at DESC, id LIMIT 1"))
                                 .bind(1, event.value(kind).toString())
                                 .one();
            if (!row) {
                problems.append(QStringLiteral("%1: no archived memory says \"%2\", so there was nothing to restore.").arg(where, event.value(kind).toString()));
                continue;
            }
            Memory::restore(database, row->value(QStringLiteral("id")).toString());
        } else if (kind == QStringLiteral("forgetAll")) {
            // Bulk: every memory that says it, whatever its kind or state.
            const QString text = event.value(kind).toString();
            const QList<QVariantMap> rows = database.prepare(QStringLiteral("SELECT id FROM memories WHERE instr(lower(content), lower(?)) > 0")).bind(1, text).all();
            if (rows.isEmpty()) {
                problems.append(QStringLiteral("%1: no memory says \"%2\", so there was nothing to forget.").arg(where, text));
            }
            for (const QVariantMap &row : rows) {
                if (database.prepare(QStringLiteral("SELECT 1 FROM memories WHERE id = ?")).bind(1, row.value(QStringLiteral("id"))).one()) {
                    Memory::forget(database, row.value(QStringLiteral("id")).toString());
                    ++forgotten;
                }
            }
        } else if (kind == QStringLiteral("remember")) {
            // A memory the person types in the Memory view (personal details
            // allowed, marked personal).
            const QVariantMap typed = event.value(kind).toMap();
            Memory::NewMemory memory;
            memory.kind = Memory::Kind::semantic;
            memory.scope = Memory::Scope::agent;
            memory.agentId = agentFor(typed.value(QStringLiteral("agent")).toString());
            memory.hatId = context.hatIds.value(typed.value(QStringLiteral("hat")).toString());
            memory.libraryId = context.libraryIds.value(typed.value(QStringLiteral("library")).toString());
            memory.subject = typed.value(QStringLiteral("subject")).toString();
            memory.content = typed.value(QStringLiteral("content")).toString();
            memory.origin = Memory::Origin::person;
            memory.personAuthored = true;
            memory.explicitRequest = true;
            memory.validFrom = stamp(day);
            memory.sources = {QVariantMap{{QStringLiteral("type"), QStringLiteral("person-edit")}, {QStringLiteral("id"), CoreValues::newId()}}};
            if (Memory::remember(database, memory).outcome == QStringLiteral("refused")) {
                problems.append(QStringLiteral("%1: the typed memory was refused.").arg(where));
            }
            ++typedMemories;
        } else if (kind == QStringLiteral("reindex")) {
            // Every conversation read again from the start, as a rebuild of
            // the memory index would.
            database.prepare(QStringLiteral("UPDATE messages SET memory_read_at = NULL")).run();
            for (const QString &chatId : std::as_const(chats)) {
                context.form ? context.form(chatId) : (void)Memory::formFromChat(database, chatId);
            }
            ++reindexes;
        } else if (kind == QStringLiteral("maintenance")) {
            (void)Memory::upgrade(database);
            ++reindexes;
        } else if (kind == QStringLiteral("lateFormation")) {
            // A formation pass reads new messages; while its answer is on the
            // way the person forgets a memory, then the answer lands. The
            // rules stand in for the model's proposals.
            const QVariantMap late = event.value(kind).toMap();
            const QString chatId = chats.value(late.value(QStringLiteral("conversation")).toString());
            if (chatId.isEmpty()) {
                problems.append(QStringLiteral("%1: conversation %2 was deleted.").arg(where, late.value(QStringLiteral("conversation")).toString()));
                continue;
            }
            for (const QVariant &item : late.value(QStringLiteral("messages")).toList()) {
                const QVariantMap message = item.toMap();
                const QString id = ChatRepository::insertMessage(database, chatId, message.value(QStringLiteral("role")).toString() == QStringLiteral("assistant")
                                                                                         ? QStringLiteral("assistant") : QStringLiteral("user"),
                                                                 message.value(QStringLiteral("content")).toString(), QStringLiteral("complete"))
                                       .value(QStringLiteral("id")).toString();
                database.prepare(QStringLiteral("UPDATE messages SET created_at = ? WHERE id = ?")).bindAll({stamp(day), id}).run();
                ++messages;
            }
            const Memory::Batch batch = Memory::collect(database, chatId);
            QList<QList<Memory::Candidate>> candidates;
            for (const Memory::Conversation &conversation : batch.owners) {
                candidates.append(Memory::extract(conversation));
            }
            if (const QString id = cardSaying(late.value(QStringLiteral("forget")).toString()); !id.isEmpty()) {
                Memory::forget(database, id);
                ++forgotten;
            } else {
                problems.append(QStringLiteral("%1: nothing to forget meanwhile.").arg(where));
            }
            (void)Memory::store(database, batch, candidates);
            ++lateAnswers;
        } else if (kind == QStringLiteral("correct")) {
            const QVariantMap correction = event.value(kind).toMap();
            const auto row = database
                                 .prepare(QStringLiteral("SELECT id FROM memories WHERE status = 'active' AND instr(lower(content), lower(?)) > 0 "
                                                         "ORDER BY valid_from DESC LIMIT 1"))
                                 .bind(1, correction.value(QStringLiteral("match")).toString())
                                 .one();
            if (!row) {
                problems.append(QStringLiteral("%1: no current memory says \"%2\", so nothing was corrected.").arg(where, correction.value(QStringLiteral("match")).toString()));
                continue;
            }
            Memory::correct(database, row->value(QStringLiteral("id")).toString(), correction.value(QStringLiteral("content")).toString());
            ++corrected;
        } else if (kind == QStringLiteral("deleteConversation")) {
            const QString chatId = chats.take(event.value(kind).toString());
            if (!chatId.isEmpty()) {
                ChatRepository::deleteChat(database, chatId);
                ++deleted;
            }
        } else if (kind == QStringLiteral("file")) {
            const QVariantMap file = event.value(kind).toMap();
            const QString library = file.value(QStringLiteral("library")).toString();
            const QString path = QDir(context.libraryRoots.value(library)).filePath(file.value(QStringLiteral("path")).toString());
            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
            QFile out(path);
            if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                problems.append(QStringLiteral("%1: can't write %2.").arg(where, path));
                continue;
            }
            out.write(file.value(QStringLiteral("content")).toString().toUtf8());
            out.close();
            QFile::setPermissions(path, QFile::ReadOwner | QFile::ReadGroup | QFile::ReadOther);
            if (context.rescan) {
                context.rescan(context.libraryIds.value(library));
            }
            ++files;
        }
    }
    noiseUntil(checkpoint + 1);
    ChatRepository::selectChat(database, QString());

    return {
        {QStringLiteral("checkpoint"), checkpoint},
        {QStringLiteral("events"), events},
        {QStringLiteral("conversations"), conversations},
        {QStringLiteral("noiseConversations"), noiseConversations},
        {QStringLiteral("messages"), messages},
        {QStringLiteral("forgotten"), forgotten},
        {QStringLiteral("archived"), archived},
        {QStringLiteral("typed"), typedMemories},
        {QStringLiteral("reindexes"), reindexes},
        {QStringLiteral("lateAnswers"), lateAnswers},
        {QStringLiteral("corrected"), corrected},
        {QStringLiteral("deleted"), deleted},
        {QStringLiteral("pauses"), pauses},
        {QStringLiteral("files"), files},
        {QStringLiteral("problems"), problems},
    };
}
}
