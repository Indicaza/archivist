#include "user_learning.h"

#include "user_hats.h"
#include "user_observations.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace
{
// A stated lasting preference or a correction of the reply.
const QRegularExpression &signalPattern()
{
    static const QRegularExpression pattern(
        QStringLiteral(
            "\\b(?:always|never|from\\s+now\\s+on|going\\s+forward|by\\s+default|i\\s+prefer|i\\s+(?:like|want)\\s+(?:it|my|you|short|long|more|less)|"
            "too\\s+(?:long|short|verbose|wordy|formal|casual|technical|basic)|(?:shorter|briefer|longer|simpler)\\s+(?:please|answers?|replies)|"
            "please\\s+(?:don'?t|stop|be\\s+more|be\\s+less)|that'?s\\s+not\\s+what\\s+i|stop\\s+\\w+ing)\\b"
        ),
        QRegularExpression::CaseInsensitiveOption
    );
    return pattern;
}

QString extractJson(const QString &text)
{
    const qsizetype start = text.indexOf(QLatin1Char('{'));
    const qsizetype end = text.lastIndexOf(QLatin1Char('}'));
    return start >= 0 && end > start ? text.mid(start, end - start + 1) : QString();
}
}

namespace UserLearning
{
Pending pending(CoreDatabase &database, const QString &chatId, const QString &hatId)
{
    Pending result;
    result.chatId = chatId;
    result.hatId = hatId == QStringLiteral("none") ? QString() : hatId;
    if (result.hatId.isEmpty()) {
        return result;
    }
    // Only what the person wrote under this Hat, and not read yet: a
    // conversation that changed Hat feeds each Hat only its own messages.
    const auto rows = database
                          .prepare(QStringLiteral(
                              "SELECT id, content, created_at FROM messages WHERE chat_id = ? AND hat_id = ? AND role = 'user' "
                              "AND status = 'complete' AND learned_at IS NULL ORDER BY created_at, id LIMIT ?"
                          ))
                          .bind(1, chatId)
                          .bind(2, result.hatId)
                          .bind(3, maxMessages)
                          .all();
    int characters = 0;
    for (const QVariantMap &row : rows) {
        QString content = row.value(QStringLiteral("content")).toString();
        if (characters >= maxCharacters) {
            break;
        }
        content = content.left(std::max(0, std::min<int>(1200, maxCharacters - characters)));
        characters += content.size();
        result.signal = result.signal || signalPattern().match(content).hasMatch();
        result.messages.append(QVariantMap{
            {QStringLiteral("id"), row.value(QStringLiteral("id"))},
            {QStringLiteral("content"), content},
            {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        });
    }
    return result;
}

bool worthAPass(const Pending &pending, bool force)
{
    if (pending.hatId.isEmpty() || pending.hatId == QStringLiteral("none") || pending.messages.isEmpty()) {
        return false;
    }
    if (force) {
        return true;
    }
    return pending.messages.size() >= messagesPerPass || (pending.signal && pending.messages.size() >= 2);
}

Pending mostPending(CoreDatabase &database, const QString &hatId)
{
    const auto rows = database
                          .prepare(QStringLiteral(
                              "SELECT messages.chat_id AS id FROM messages JOIN chats ON chats.id = messages.chat_id "
                              "WHERE messages.hat_id = ? AND messages.role = 'user' AND messages.status = 'complete' "
                              "AND messages.learned_at IS NULL AND chats.archived_at IS NULL "
                              "GROUP BY messages.chat_id ORDER BY COUNT(*) DESC, MAX(messages.created_at) DESC LIMIT 1"
                          ))
                          .bind(1, hatId)
                          .all();
    return rows.isEmpty() ? Pending{} : pending(database, rows.first().value(QStringLiteral("id")).toString(), hatId);
}

QString instructions()
{
    return QStringLiteral(
        "You help Archivist learn how one person likes to work with AI, so later replies suit them better. "
        "Read their messages and note only durable, useful patterns about collaboration: preferred response length and structure, "
        "communication style, technical familiarity with specific subjects, how they approach problems, recurring workflows, stated "
        "interests and preferences, and corrections or explicit feedback they gave.\n"
        "Rules:\n"
        "- Every note must rest on what the person actually wrote; cite the message numbers it rests on.\n"
        "- Prefer what they said outright. Mark an inference with a lower confidence (0.3-0.6); a direct statement may be 0.7-0.9.\n"
        "- Never infer or record health, religion, politics, sexuality, gender identity, ethnicity, nationality, finances, legal matters or other sensitive traits, even if mentioned.\n"
        "- Never record facts about other people, secrets, credentials or the content of their work; only how they like to work.\n"
        "- Don't repeat a note listed as already known. Don't pad: return no notes when nothing durable stands out.\n"
        "- Write each note as one plain sentence about the person, under 200 characters, e.g. \"Prefers short answers with code first.\"\n"
        "Answer with JSON only: {\"observations\":[{\"category\":\"response-style|communication|expertise|approach|workflow|interest|feedback|collaboration\","
        "\"content\":\"...\",\"confidence\":0.0,\"messages\":[1]}]} with at most %1 notes."
    ).arg(maxObservations);
}

QString input(const Pending &pending, const QVariantList &known)
{
    QStringList lines{QStringLiteral("The person's recent messages:")};
    int number = 1;
    for (const QVariant &value : pending.messages) {
        lines << QStringLiteral("[%1] %2").arg(number++).arg(value.toMap().value(QStringLiteral("content")).toString());
    }
    // A bounded sample of what is already known, newest first, so the
    // request stays small however much has been learned.
    QStringList knownLines;
    int knownCharacters = 0;
    for (const QVariant &value : known) {
        const QString line = QStringLiteral("- %1").arg(value.toMap().value(QStringLiteral("content")).toString());
        if (knownLines.size() >= maxKnown || knownCharacters + line.size() > maxKnownCharacters) {
            break;
        }
        knownCharacters += line.size();
        knownLines << line;
    }
    if (!knownLines.isEmpty()) {
        lines << QString() << QStringLiteral("Already known (don't repeat):") << knownLines;
    }
    return lines.join(QLatin1Char('\n'));
}

QVariantList parse(const QString &reply, const Pending &pending, QString *error)
{
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(extractJson(reply).toUtf8(), &parseError);
    if (!document.isObject()) {
        if (error) {
            *error = QStringLiteral("The learner's answer wasn't JSON.");
        }
        return {};
    }
    QVariantList result;
    for (const QJsonValue &value : document.object().value(QStringLiteral("observations")).toArray()) {
        if (result.size() >= maxObservations) {
            break;
        }
        const QJsonObject item = value.toObject();
        const QString category = item.value(QStringLiteral("category")).toString();
        const QString content = item.value(QStringLiteral("content")).toString().simplified();
        if (!UserObservations::categories().contains(category) || content.isEmpty() || content.size() > UserObservations::contentLimit
            || UserObservations::touchesSensitiveTraits(content)) {
            continue;
        }
        QVariantList evidence;
        for (const QJsonValue &number : item.value(QStringLiteral("messages")).toArray()) {
            const int index = number.toInt() - 1;
            if (index < 0 || index >= pending.messages.size()) {
                continue;
            }
            const QVariantMap message = pending.messages.at(index).toMap();
            evidence.append(QVariantMap{
                {QStringLiteral("chatId"), pending.chatId},
                {QStringLiteral("messageId"), message.value(QStringLiteral("id"))},
            });
        }
        // An unsupported inference is never kept.
        if (evidence.isEmpty()) {
            continue;
        }
        result.append(QVariantMap{
            {QStringLiteral("category"), category},
            {QStringLiteral("content"), content},
            {QStringLiteral("confidence"), std::clamp(item.value(QStringLiteral("confidence")).toDouble(0.5), 0.05, 0.95)},
            {QStringLiteral("evidence"), evidence},
        });
    }
    return result;
}

void markRead(CoreDatabase &database, const Pending &pending)
{
    for (const QVariant &value : pending.messages) {
        database
            .prepare(QStringLiteral("UPDATE messages SET learned_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE id = ? AND learned_at IS NULL"))
            .bind(1, value.toMap().value(QStringLiteral("id")))
            .run();
    }
}
}
