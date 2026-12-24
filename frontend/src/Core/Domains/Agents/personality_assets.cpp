#include "personality_assets.h"

#include "agent_schemas.h"
#include "personality_extensions.h"

#include "Core/Support/json_values.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QStringList>

namespace
{
// A line that is a section heading, after any number of backslashes:
// "# Personality", "\# Personality", "\\# Instructions"...
const QRegularExpression &markerLine()
{
    static const QRegularExpression pattern(QStringLiteral("^(\\\\*)(# (?:Personality|Instructions))\\s*$"));
    return pattern;
}

QString escapeMarkers(const QString &text)
{
    QStringList lines = text.split(QLatin1Char('\n'));
    for (QString &line : lines) {
        const QRegularExpressionMatch match = markerLine().match(line);
        if (match.hasMatch()) {
            line = QLatin1Char('\\') + line;
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString unescapeMarker(const QString &line)
{
    const QRegularExpressionMatch match = markerLine().match(line);
    return match.hasMatch() && !match.captured(1).isEmpty() ? line.mid(1) : line;
}

const QRegularExpression &idPattern()
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$"));
    return pattern;
}

bool fail(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
    return false;
}
}

namespace PersonalityAssets
{
std::optional<QVariantMap> parse(const QString &input, QString *error)
{
    QString text = input;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    const QStringList lines = text.split(QLatin1Char('\n'));
    if (lines.isEmpty() || lines.first().trimmed() != QStringLiteral("---")) {
        fail(error, QStringLiteral("A personality starts with a --- header line."));
        return std::nullopt;
    }

    QVariantMap header;
    qsizetype end = -1;
    for (qsizetype index = 1; index < lines.size(); ++index) {
        const QString line = lines.at(index);
        if (line.trimmed() == QStringLiteral("---")) {
            end = index;
            break;
        }
        if (line.trimmed().isEmpty() || line.trimmed().startsWith(QLatin1Char('#'))) {
            continue;
        }
        const qsizetype colon = line.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            fail(error, QStringLiteral("Header line %1 isn't \"key: value\".").arg(index + 1));
            return std::nullopt;
        }
        const QString key = line.left(colon).trimmed();
        if (header.contains(key)) {
            fail(error, QStringLiteral("The header sets \"%1\" twice.").arg(key));
            return std::nullopt;
        }
        header.insert(key, line.mid(colon + 1).trimmed());
    }

    if (end < 0) {
        fail(error, QStringLiteral("The header has no closing --- line."));
        return std::nullopt;
    }

    for (auto key = header.constBegin(); key != header.constEnd(); ++key) {
        static const QStringList known{
            QStringLiteral("id"), QStringLiteral("version"), QStringLiteral("title"), QStringLiteral("role"), QStringLiteral("summary"),
            QStringLiteral("extensions"),
        };
        if (!known.contains(key.key())) {
            fail(error, QStringLiteral("Unknown header key \"%1\" (known: %2).").arg(key.key(), known.join(QStringLiteral(", "))));
            return std::nullopt;
        }
    }

    const QString id = header.value(QStringLiteral("id")).toString();
    if (!idPattern().match(id).hasMatch()) {
        fail(error, QStringLiteral("id must be lowercase letters, digits and -, up to 64 characters."));
        return std::nullopt;
    }

    bool ok = false;
    const int version = header.value(QStringLiteral("version")).toString().toInt(&ok);
    if (!ok || version < 1) {
        fail(error, QStringLiteral("version must be a whole number of at least 1."));
        return std::nullopt;
    }

    // An empty body is a neutral Agent, which is allowed.
    const QString instructions = lines.mid(end + 1).join(QLatin1Char('\n')).trimmed();
    QVariantMap extensions;
    if (header.contains(QStringLiteral("extensions"))) {
        QJsonParseError parseError;
        const QJsonDocument json = QJsonDocument::fromJson(header.value(QStringLiteral("extensions")).toString().toUtf8(), &parseError);
        QString reason;
        const auto normalized = json.isObject() ? PersonalityExtensions::normalize(json.object().toVariantMap(), &reason) : std::nullopt;
        if (!normalized) {
            fail(error, reason.isEmpty() ? QStringLiteral("extensions must be a JSON object on one line.") : QStringLiteral("extensions: ") + reason);
            return std::nullopt;
        }
        extensions = *normalized;
    }
    // The same limits as a saved Agent (agent_schemas.h), for both texts.
    if (instructions.size() > AgentSchemas::maximumPersonalityLength + AgentSchemas::maximumInstructionsLength + 64) {
        fail(error, QStringLiteral("The personality and instructions are longer than %1 characters together.")
                        .arg(AgentSchemas::maximumPersonalityLength + AgentSchemas::maximumInstructionsLength));
        return std::nullopt;
    }

    // Optional sections: a body that starts with "# Personality" or
    // "# Instructions" is split at those exact lines; any other body is the
    // instructions alone (every file written before format 2).
    QString personalityText;
    QString instructionText = instructions;
    const QString firstLine = instructions.section(QLatin1Char('\n'), 0, 0).trimmed();
    if (firstLine == QLatin1String("# Personality") || firstLine == QLatin1String("# Instructions")) {
        QString *current = nullptr;
        QStringList personalityLines;
        QStringList instructionLines;
        for (const QString &line : instructions.split(QLatin1Char('\n'))) {
            // Exactly the heading at the start of a line: an indented one,
            // or one written with a backslash, is text (write()).
            const QString bare = QString(line).remove(QRegularExpression(QStringLiteral("\\s+$")));
            if (bare == QLatin1String("# Personality")) {
                current = &personalityText;
                continue;
            }
            if (bare == QLatin1String("# Instructions")) {
                current = &instructionText;
                continue;
            }
            (current == &personalityText ? personalityLines : instructionLines).append(unescapeMarker(line));
        }
        personalityText = personalityLines.join(QLatin1Char('\n')).trimmed();
        instructionText = instructionLines.join(QLatin1Char('\n')).trimmed();
    }

    return QVariantMap{
        {QStringLiteral("id"), id},
        {QStringLiteral("version"), version},
        {QStringLiteral("title"), header.value(QStringLiteral("title")).toString()},
        {QStringLiteral("role"), header.value(QStringLiteral("role")).toString()},
        {QStringLiteral("summary"), header.value(QStringLiteral("summary")).toString()},
        {QStringLiteral("personality"), personalityText},
        {QStringLiteral("instructions"), instructionText},
        {QStringLiteral("extensions"), extensions},
        {QStringLiteral("sha256"), JsonValues::sha256Hex(text.toUtf8())},
    };
}

QString write(const QVariantMap &personality)
{
    const auto oneLine = [](const QString &value) { return QString(value).replace(QLatin1Char('\n'), QLatin1Char(' ')).replace(QLatin1Char('\r'), QLatin1Char(' ')).trimmed(); };
    QString out = QStringLiteral("---\nid: %1\nversion: %2\n")
                      .arg(personality.value(QStringLiteral("id")).toString())
                      .arg(std::max(1, personality.value(QStringLiteral("version")).toInt()));
    for (const QString &key : {QStringLiteral("title"), QStringLiteral("role"), QStringLiteral("summary")}) {
        const QString value = oneLine(personality.value(key).toString());
        if (!value.isEmpty()) {
            out.append(QStringLiteral("%1: %2\n").arg(key, value));
        }
    }
    const QVariantMap extensions = personality.value(QStringLiteral("extensions")).toMap();
    if (!extensions.isEmpty()) {
        out.append(QStringLiteral("extensions: %1\n").arg(QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(extensions)).toJson(QJsonDocument::Compact))));
    }
    out.append(QStringLiteral("---\n"));
    // Both sections always, so the file says which text is which.
    out.append(QStringLiteral("# Personality\n"));
    const QString text = personality.value(QStringLiteral("personality")).toString().trimmed();
    if (!text.isEmpty()) {
        out.append(escapeMarkers(text) + QLatin1Char('\n'));
    }
    out.append(QStringLiteral("# Instructions\n"));
    const QString instructions = personality.value(QStringLiteral("instructions")).toString().trimmed();
    if (!instructions.isEmpty()) {
        out.append(escapeMarkers(instructions) + QLatin1Char('\n'));
    }
    return out;
}

std::optional<QVariantMap> load(const QString &directory, const QString &id, QString *error)
{
    if (!idPattern().match(id).hasMatch()) {
        fail(error, QStringLiteral("\"%1\" isn't a personality id.").arg(id));
        return std::nullopt;
    }

    QFile file(QDir(directory).filePath(id + QStringLiteral(".md")));
    if (!file.open(QIODevice::ReadOnly)) {
        fail(error, QStringLiteral("Personality \"%1\" wasn't found in %2.").arg(id, QDir::toNativeSeparators(directory)));
        return std::nullopt;
    }

    QString reason;
    auto personality = parse(QString::fromUtf8(file.readAll()), &reason);
    if (!personality) {
        fail(error, QStringLiteral("%1.md: %2").arg(id, reason));
        return std::nullopt;
    }
    if (personality->value(QStringLiteral("id")).toString() != id) {
        fail(error, QStringLiteral("%1.md says its id is \"%2\".").arg(id, personality->value(QStringLiteral("id")).toString()));
        return std::nullopt;
    }
    return personality;
}

QVariantMap agentFields(const QVariantMap &personality)
{
    return {
        {QStringLiteral("role"), personality.value(QStringLiteral("role")).toString()},
        {QStringLiteral("personality"),
         QVariantMap{
             {QStringLiteral("text"), personality.value(QStringLiteral("personality")).toString()},
             {QStringLiteral("extensions"), personality.value(QStringLiteral("extensions")).toMap()},
         }},
        {QStringLiteral("instructions"), personality.value(QStringLiteral("instructions")).toString()},
    };
}
}
