#include "memory_formation.h"

#include "Core/Domains/UserIntelligence/user_observations.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace
{
QString nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QStringList sentences(const QString &text)
{
    // Sentence ends: ". " "! " "? " or a line break. File names and
    // versions ("v2.3", "main.cpp") survive because a space must follow.
    static const QRegularExpression boundary(QStringLiteral("(?<=[.!?])\\s+|\\n+"));
    QStringList result;
    for (const QString &part : text.split(boundary, Qt::SkipEmptyParts)) {
        const QString sentence = part.trimmed();
        if (!sentence.isEmpty()) {
            result.append(sentence);
        }
    }
    return result;
}

QString capitalized(QString text)
{
    text = text.trimmed();
    if (!text.isEmpty()) {
        text[0] = text.at(0).toUpper();
    }
    if (!text.isEmpty() && !QStringLiteral(".!?").contains(text.back())) {
        text += QLatin1Char('.');
    }
    return text;
}

bool hedged(const QString &sentence)
{
    static const QRegularExpression hedge(
        QStringLiteral("\\b(?:maybe|perhaps|i\\s+think|i\\s+guess|probably|might|not\\s+sure|i\\s+wonder|possibly|could\\s+be|what\\s+if|hypothetically|imagine)\\b"),
        QRegularExpression::CaseInsensitiveOption
    );
    return hedge.match(sentence).hasMatch();
}

bool isQuestion(const QString &sentence)
{
    static const QRegularExpression interrogative(
        QStringLiteral("^(?:who|what|when|where|why|how|which|is|are|was|were|do|does|did|can|could|would|should|will|shall|may)\\b"),
        QRegularExpression::CaseInsensitiveOption
    );
    return sentence.endsWith(QLatin1Char('?')) || interrogative.match(sentence).hasMatch();
}

// The subject of "<subject> is/are/was/... <value>", or empty.
QString subjectOf(const QString &statement)
{
    static const QRegularExpression copula(
        QStringLiteral("^(.{3,80}?)\\s+(?:is\\s+now|are\\s+now|has\\s+been\\s+(?:renamed|moved|changed)\\s+to|was\\s+(?:renamed|moved|changed)\\s+to|"
                       "(?:got\\s+)?(?:renamed|moved|changed|switched)\\s+to|is\\s+called|are\\s+called|is\\s+named|is|are|lives\\s+in|lives\\s+at|"
                       "belongs\\s+to|owns|uses|runs\\s+on|happens\\s+(?:on|in|at))\\s+(.+)$"),
        QRegularExpression::CaseInsensitiveOption
    );
    const auto match = copula.match(statement.trimmed());
    if (!match.hasMatch()) {
        return {};
    }
    QString subject = match.captured(1);
    // "Big news: after the refit, the ship is now ...": the subject is the
    // phrase after the last clause break.
    const qsizetype lastBreak = std::max({subject.lastIndexOf(QLatin1Char(':')), subject.lastIndexOf(QLatin1Char(',')), subject.lastIndexOf(QLatin1Char(';')),
                                          subject.lastIndexOf(QStringLiteral(" - ")), subject.lastIndexOf(QStringLiteral("—"))});
    if (lastBreak >= 0) {
        subject = subject.mid(lastBreak + 1);
    }
    // "We think the X" / "So the X": drop leading filler.
    static const QRegularExpression filler(QStringLiteral("^(?:so|and|but|also|ok(?:ay)?|well|now|today|currently|btw|by\\s+the\\s+way)[,\\s]+"),
                                           QRegularExpression::CaseInsensitiveOption);
    subject.remove(filler);
    // A pronoun or a clause is not a subject.
    static const QRegularExpression pronoun(QStringLiteral("^(?:it|this|that|there|here|he|she|they|we|i|you|which|what|who)$"),
                                            QRegularExpression::CaseInsensitiveOption);
    if (pronoun.match(subject.trimmed()).hasMatch() || subject.split(QLatin1Char(' '), Qt::SkipEmptyParts).size() > 8) {
        return {};
    }
    return Memory::normalizeSubject(subject);
}

struct Rule
{
    QString name;
    QRegularExpression pattern;
    QString kind;
    double importance;
};

const QList<Rule> &rules()
{
    using QRE = QRegularExpression;
    static const QList<Rule> list{
        // Explicitly asked to remember: the strongest signal.
        {QStringLiteral("explicit"),
         QRE(QStringLiteral("^(?:please\\s+)?(?:remember|note|keep\\s+in\\s+mind|don'?t\\s+forget|for\\s+the\\s+record|fyi|for\\s+future\\s+reference|important)"
                            "(?:\\s+that)?\\s*[:,\\-]?\\s+(.{6,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.8},
        // Rules for how to work from now on.
        {QStringLiteral("procedure"),
         QRE(QStringLiteral("^((?:from\\s+now\\s+on|going\\s+forward|in\\s+the\\s+future|whenever|every\\s+time|always|never)\\b.{6,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::procedural,
         0.75},
        {QStringLiteral("procedure-steps"),
         QRE(QStringLiteral("^((?:the\\s+(?:way|steps?|process|procedure|workflow)\\s+(?:to|for)|to\\s+(?:deploy|release|build|ship|publish|run|test|restore|onboard)\\b).{10,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::procedural,
         0.7},
        // Decisions.
        {QStringLiteral("decision"),
         QRE(QStringLiteral("^((?:we|i)\\s+(?:have\\s+)?(?:decided|agreed|chose|settled\\s+on|are\\s+going\\s+with|went\\s+with|picked)\\b.{4,}|decision\\s*:\\s*.{4,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.75},
        // Changes: a newer fact replaces an older one.
        {QStringLiteral("change"),
         QRE(QStringLiteral("^(.{3,80}?\\s+(?:is\\s+now|are\\s+now|(?:has\\s+been|was|got)\\s+(?:renamed|moved|changed|switched)\\s+to|(?:renamed|moved|changed|switched)\\s+to)\\s+.{2,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.7},
        // Plans for this conversation's task.
        {QStringLiteral("plan"),
         QRE(QStringLiteral("^((?:the\\s+plan\\s+is|next\\s+(?:step|steps)\\s+(?:is|are)|our\\s+goal\\s+is|the\\s+goal\\s+is|todo\\s*:|to-do\\s*:)\\b.{4,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::working,
         0.6},
        // A plain short statement of fact: "The staging bridge number is 4471."
        {QStringLiteral("statement"),
         QRE(QStringLiteral("^((?:the|our|my|their|his|her)\\s+.{2,70}?\\s+(?:is|are|is\\s+called|are\\s+called|lives\\s+in|belongs\\s+to)\\s+.{2,120})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.45},
    };
    return list;
}

QVariantMap settings(CoreDatabase &database)
{
    const auto row = database.prepare(QStringLiteral("SELECT settings_json FROM user_profile WHERE id = 1")).one();
    if (!row) {
        return {};
    }
    return QJsonDocument::fromJson(row->value(QStringLiteral("settings_json")).toString().toUtf8()).object().toVariantMap();
}

// "On 2026-12-20, in “Atlas deploy”: the person asked …; decided …."
QString episode(const Memory::Conversation &conversation, const QList<Memory::Candidate> &kept)
{
    QString date;
    QString firstAsk;
    for (const Memory::Message &message : conversation.messages) {
        if (message.role != QStringLiteral("user")) {
            continue;
        }
        if (date.isEmpty()) {
            date = message.createdAt.left(10);
        }
        if (firstAsk.isEmpty()) {
            firstAsk = message.content.simplified().left(160);
        }
    }
    if (firstAsk.isEmpty()) {
        return {};
    }
    QStringList decided;
    for (const Memory::Candidate &candidate : kept) {
        if (candidate.rule == QStringLiteral("decision") || candidate.rule == QStringLiteral("change") || candidate.rule == QStringLiteral("explicit")) {
            decided.append(candidate.memory.content.left(140));
        }
        if (decided.size() >= 3) {
            break;
        }
    }
    QString text = QStringLiteral("On %1, in “%2”, the person started with: “%3”").arg(date, conversation.title.left(80), firstAsk);
    if (!decided.isEmpty()) {
        text += QStringLiteral(" Outcome: ") + decided.join(QLatin1Char(' '));
    }
    return text.left(Memory::contentLimit);
}
}

namespace Memory
{
bool looksLikeCredential(const QString &text)
{
    static const QRegularExpression secretWord(
        QStringLiteral("\\b(?:password|passwd|passphrase|pass\\s*code|passcode|pin\\s+(?:code|number)?|api[\\s_-]?key|secret|token|private\\s+key|ssh\\s+key|credentials?|otp|2fa\\s+code)\\b"),
        QRegularExpression::CaseInsensitiveOption
    );
    static const QRegularExpression keyShape(QStringLiteral("\\b(?:sk-[A-Za-z0-9_\\-]{12,}|ghp_[A-Za-z0-9]{20,}|AKIA[0-9A-Z]{16}|[A-Za-z0-9+/=_\\-]{32,})\\b"));
    return secretWord.match(text).hasMatch() || keyShape.match(text).hasMatch();
}

QList<Candidate> extract(const Conversation &conversation)
{
    QList<Candidate> result;
    QSet<QString> seen;
    for (const Message &message : conversation.messages) {
        // Only what the person wrote. An assistant's earlier assertion is
        // never remembered as fact.
        if (message.role != QStringLiteral("user")) {
            continue;
        }
        for (const QString &raw : sentences(message.content)) {
            if (raw.size() < 8 || raw.size() > 400 || looksLikeCredential(raw) || UserObservations::touchesSensitiveTraits(raw)) {
                continue;
            }
            for (const Rule &rule : rules()) {
                const auto match = rule.pattern.match(raw);
                if (!match.hasMatch()) {
                    continue;
                }
                QString statement = match.captured(1).trimmed();
                // "Remember: which room?" is still a question.
                if (isQuestion(statement) || isQuestion(raw)) {
                    break;
                }
                const bool uncertain = hedged(statement);
                if (uncertain && rule.name != QStringLiteral("explicit")) {
                    break;
                }
                statement = capitalized(statement);
                if (statement.size() > contentLimit || seen.contains(statement.toLower())) {
                    break;
                }
                seen.insert(statement.toLower());
                Candidate candidate;
                candidate.rule = rule.name;
                NewMemory &memory = candidate.memory;
                memory.kind = rule.kind;
                memory.scope = Scope::agent;
                memory.agentId = conversation.agentId;
                memory.hatId = conversation.hatId;
                memory.libraryId = conversation.libraryId;
                memory.chatId = rule.kind == Kind::working ? conversation.chatId : QString();
                memory.subject = rule.kind == Kind::procedural ? QString() : subjectOf(statement);
                if (rule.kind == Kind::working && memory.subject.isEmpty()) {
                    memory.subject = QStringLiteral("plan");
                }
                memory.content = statement;
                memory.origin = Origin::person;
                memory.importance = rule.importance;
                memory.confidence = uncertain ? 0.5 : 0.85;
                memory.validFrom = message.createdAt;
                memory.sources = {QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("chat-message")},
                    {QStringLiteral("chatId"), conversation.chatId},
                    {QStringLiteral("messageId"), message.id},
                }};
                result.append(candidate);
                break;
            }
        }
    }
    return result;
}

bool formationEnabled(CoreDatabase &database)
{
    return settings(database).value(QStringLiteral("memoryEnabled"), true).toBool();
}

void setFormationEnabled(CoreDatabase &database, bool enabled)
{
    QVariantMap values = settings(database);
    values.insert(QStringLiteral("memoryEnabled"), enabled);
    const QString json = QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(values)).toJson(QJsonDocument::Compact));
    database.prepare(QStringLiteral("INSERT INTO user_profile (id, settings_json) VALUES (1, ?1) ON CONFLICT(id) DO UPDATE SET settings_json = ?1"))
        .bind(1, json)
        .run();
}

FormationResult formFromChat(CoreDatabase &database, const QString &chatId)
{
    FormationResult result;
    if (!formationEnabled(database)) {
        return result;
    }
    const auto chat = database.prepare(QStringLiteral("SELECT id, title, library_id FROM chats WHERE id = ?")).bind(1, chatId).one();
    if (!chat) {
        return result;
    }
    // Who the messages belong to is recorded per message (who answered,
    // under which Hat). Memories go exactly there.
    auto statement = database.prepare(QStringLiteral(
        "SELECT id, role, content, created_at, agent_id, hat_id, memory_read_at FROM messages "
        "WHERE chat_id = ? AND status = 'complete' ORDER BY created_at, rowid"
    ));
    statement.bind(1, chatId);
    const QList<QVariantMap> rows = statement.all();

    // Group unread messages by owner (Agent, Hat): a conversation that
    // changed Hat forms each part's memories under its own Hat.
    QHash<QString, Conversation> byOwner;
    QHash<QString, Conversation> wholeByOwner;
    QStringList read;
    for (const QVariantMap &row : rows) {
        const QString agentId = row.value(QStringLiteral("agent_id")).toString();
        const QString hatId = row.value(QStringLiteral("hat_id")).toString();
        if (agentId.isEmpty() || hatId.isEmpty() || hatId == QStringLiteral("none")) {
            continue;
        }
        const QString owner = agentId + QLatin1Char('|') + hatId;
        const Message message{row.value(QStringLiteral("id")).toString(), row.value(QStringLiteral("role")).toString(),
                              row.value(QStringLiteral("content")).toString(), row.value(QStringLiteral("created_at")).toString()};
        for (QHash<QString, Conversation> *map : {&wholeByOwner, &byOwner}) {
            if (map == &byOwner && !row.value(QStringLiteral("memory_read_at")).isNull()) {
                continue;
            }
            Conversation &conversation = (*map)[owner];
            conversation.chatId = chatId;
            conversation.title = chat->value(QStringLiteral("title")).toString();
            conversation.agentId = agentId;
            conversation.hatId = hatId;
            conversation.libraryId = chat->value(QStringLiteral("library_id")).toString();
            conversation.messages.append(message);
        }
        if (row.value(QStringLiteral("memory_read_at")).isNull()) {
            read.append(message.id);
        }
    }
    if (read.isEmpty()) {
        return result;
    }

    database.transaction([&]() {
        for (auto it = byOwner.cbegin(); it != byOwner.cend(); ++it) {
            const QList<Candidate> kept = extract(it.value());
            for (const Candidate &candidate : kept) {
                const Remembered remembered = remember(database, candidate.memory);
                if (remembered.outcome == QStringLiteral("merged")) {
                    ++result.merged;
                } else {
                    ++result.created;
                }
                result.superseded += remembered.supersededIds.size();
                result.memoryIds.append(remembered.memory.value(QStringLiteral("id")).toString());
            }
            // One episodic memory per conversation and owner, refreshed as
            // the conversation grows (same subject: the newer replaces it).
            const Conversation &whole = wholeByOwner.value(it.key());
            const QString text = episode(whole, extract(whole));
            if (!text.isEmpty() && whole.messages.size() >= 2) {
                NewMemory memory;
                memory.kind = Kind::episodic;
                memory.scope = Scope::agent;
                memory.agentId = whole.agentId;
                memory.hatId = whole.hatId;
                memory.libraryId = whole.libraryId;
                memory.subject = QStringLiteral("conversation ") + chatId;
                memory.content = text;
                memory.origin = Origin::summary;
                memory.importance = 0.3;
                memory.confidence = 0.7;
                memory.validFrom = whole.messages.first().createdAt;
                memory.sources = {QVariantMap{{QStringLiteral("type"), QStringLiteral("chat")}, {QStringLiteral("chatId"), chatId}}};
                // Replace this conversation's earlier episode.
                database.prepare(QStringLiteral("DELETE FROM memories WHERE kind = 'episodic' AND subject = ? AND agent_id = ? AND IFNULL(hat_id, '') = ?"))
                    .bindAll({normalizeSubject(memory.subject), whole.agentId, whole.hatId})
                    .run();
                remember(database, memory);
            }
        }
        const QString now = nowIso();
        for (const QString &id : read) {
            database.prepare(QStringLiteral("UPDATE messages SET memory_read_at = ? WHERE id = ?")).bindAll({now, id}).run();
        }
        result.read = read.size();
    });
    return result;
}
}
