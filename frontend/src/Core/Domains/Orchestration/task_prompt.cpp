#include "task_prompt.h"

#include "task_contracts.h"
#include "Core/Domains/AI/agent_instructions.h"
#include "Core/Support/core_values.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>
#include <tuple>

namespace
{
const QString workingRules = QStringLiteral(
    "You are working on an assigned task, not chatting. Work only from the assignment below; you have no other "
    "conversation, files or tools in this task. Do not claim to have run, read or verified anything you could not.\n\n"
    "Answer with exactly one JSON object and nothing else, shaped like this:\n"
    "{\n"
    "  \"summary\": \"the work completed\",\n"
    "  \"decisions\": [\"a choice you made and why\"],\n"
    "  \"artifacts\": [{\"kind\": \"note\", \"ref\": \"a short name\", \"summary\": \"the content or where it is\"}],\n"
    "  \"verification\": [{\"check\": \"what you checked\", \"outcome\": \"passed|failed|skipped\", \"details\": \"\"}],\n"
    "  \"outstandingIssues\": [\"what is still wrong or unknown\"],\n"
    "  \"followUps\": [\"work you suggest next\"],\n"
    "  \"acceptance\": [{\"criterion\": \"copied exactly from the assignment\", \"met\": true, \"evidence\": \"why\"}]\n"
    "}\n"
    "Give one acceptance entry for every acceptance criterion, with the criterion text copied exactly. Say met: false "
    "when you could not meet or check it; an honest false is better than an unsupported true. Artifact kinds: file, "
    "artifact, task, decision, note."
);

void addList(QStringList &lines, const QString &heading, const QVariant &values)
{
    const QVariantList items = values.toList();
    if (items.isEmpty()) {
        return;
    }
    lines.append(QString());
    lines.append(heading);
    for (const QVariant &item : items) {
        lines.append(QStringLiteral("- %1").arg(item.toString()));
    }
}

void addText(QStringList &lines, const QString &heading, const QVariant &value)
{
    const QString text = value.toString().trimmed();
    if (text.isEmpty()) {
        return;
    }
    lines.append(QString());
    lines.append(heading);
    lines.append(text);
}

// The first balanced {...} in `text`, skipping braces inside JSON strings.
QString firstObject(const QString &text)
{
    const qsizetype start = text.indexOf(QLatin1Char('{'));
    if (start < 0) {
        return {};
    }

    int depth = 0;
    bool inString = false;
    bool escaped = false;

    for (qsizetype index = start; index < text.size(); ++index) {
        const QChar character = text.at(index);
        if (inString) {
            if (escaped) {
                escaped = false;
            } else if (character == QLatin1Char('\\')) {
                escaped = true;
            } else if (character == QLatin1Char('"')) {
                inString = false;
            }
            continue;
        }
        if (character == QLatin1Char('"')) {
            inString = true;
        } else if (character == QLatin1Char('{')) {
            ++depth;
        } else if (character == QLatin1Char('}') && --depth == 0) {
            return text.mid(start, index - start + 1);
        }
    }

    return {};
}
}

namespace TaskPrompt
{
QString instructions(const QVariantMap &definition)
{
    const QString agent = AgentInstructions::build(definition).trimmed();
    return agent.isEmpty() ? workingRules : agent + QStringLiteral("\n\n") + workingRules;
}

QString input(const QVariantMap &task)
{
    const QVariantMap assignment = task.value(QStringLiteral("assignment")).toMap();
    QStringList lines;

    lines.append(QStringLiteral("# Task: %1").arg(assignment.value(QStringLiteral("title")).toString()));
    addText(lines, QStringLiteral("## Objective"), assignment.value(QStringLiteral("objective")));
    addText(lines, QStringLiteral("## Your role"), assignment.value(QStringLiteral("role")));
    addList(lines, QStringLiteral("## Context"), assignment.value(QStringLiteral("context")));

    QVariantList references;
    for (const QVariant &item : assignment.value(QStringLiteral("references")).toList()) {
        const QVariantMap reference = item.toMap();
        QString line = QStringLiteral("%1: %2").arg(
            reference.value(QStringLiteral("kind")).toString(),
            reference.value(QStringLiteral("ref")).toString()
        );
        if (!reference.value(QStringLiteral("summary")).toString().isEmpty()) {
            line += QStringLiteral(" (%1)").arg(reference.value(QStringLiteral("summary")).toString());
        }
        references.append(line);
    }
    addList(lines, QStringLiteral("## References"), references);
    addList(lines, QStringLiteral("## Constraints"), assignment.value(QStringLiteral("constraints")));
    addList(lines, QStringLiteral("## You own"), assignment.value(QStringLiteral("ownership")));

    QVariantList deliverables;
    for (const QVariant &item : assignment.value(QStringLiteral("deliverables")).toList()) {
        const QVariantMap deliverable = item.toMap();
        QString line = QStringLiteral("%1 (%2)").arg(
            deliverable.value(QStringLiteral("name")).toString(),
            deliverable.value(QStringLiteral("kind")).toString()
        );
        if (!deliverable.value(QStringLiteral("description")).toString().isEmpty()) {
            line += QStringLiteral(": %1").arg(deliverable.value(QStringLiteral("description")).toString());
        }
        deliverables.append(line);
    }
    addList(lines, QStringLiteral("## Deliverables"), deliverables);
    addList(lines, QStringLiteral("## Acceptance criteria"), assignment.value(QStringLiteral("acceptanceCriteria")));

    const QVariantMap checkpoint = task.value(QStringLiteral("checkpoint")).toMap();
    addList(lines, QStringLiteral("## Answers to your questions"), checkpoint.value(QStringLiteral("answers")));
    addList(lines, QStringLiteral("## Review feedback on your previous result"), checkpoint.value(QStringLiteral("reviewFeedback")));
    addText(
        lines,
        QStringLiteral("## Your previous attempt was not accepted"),
        checkpoint.value(QStringLiteral("lastError"))
    );

    return lines.join(QLatin1Char('\n'));
}

QJsonObject requestBody(const QVariantMap &definition, const QVariantMap &task, bool chatCompletions)
{
    const QVariantMap generation = definition.value(QStringLiteral("generation")).toMap();
    const QString model = generation.value(QStringLiteral("model")).toString();
    const QString system = instructions(definition);
    const QString user = input(task);
    QJsonObject body{{QStringLiteral("model"), model}, {QStringLiteral("stream"), true}};

    if (chatCompletions) {
        body.insert(
            QStringLiteral("messages"),
            QJsonArray{
                QJsonObject{{QStringLiteral("role"), QStringLiteral("system")}, {QStringLiteral("content"), system}},
                QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), user}},
            }
        );
        // So a local server reports token usage at the end of the stream.
        body.insert(QStringLiteral("stream_options"), QJsonObject{{QStringLiteral("include_usage"), true}});
    } else {
        body.insert(QStringLiteral("instructions"), system);
        body.insert(
            QStringLiteral("input"),
            QJsonArray{QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), user}}}
        );
        body.insert(QStringLiteral("store"), false);
    }

    for (const auto &[key, chatKey, field] : {
             std::tuple{QStringLiteral("max_output_tokens"), QStringLiteral("max_tokens"), QStringLiteral("maxOutputTokens")},
             std::tuple{QStringLiteral("temperature"), QStringLiteral("temperature"), QStringLiteral("temperature")},
             std::tuple{QStringLiteral("top_p"), QStringLiteral("top_p"), QStringLiteral("topP")},
         }) {
        const QVariant value = generation.value(field);
        if (!CoreValues::isNullish(value)) {
            body.insert(chatCompletions ? chatKey : key, QJsonValue::fromVariant(value));
        }
    }

    return body;
}

std::optional<QVariantMap> parseResult(const QString &reply, QString *error)
{
    const QString json = firstObject(reply);
    if (json.isEmpty()) {
        if (error) {
            *error = QStringLiteral("The reply had no JSON result object.");
        }
        return std::nullopt;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8(), &parseError);
    if (!document.isObject()) {
        if (error) {
            *error = QStringLiteral("The result was not valid JSON (%1).").arg(parseError.errorString());
        }
        return std::nullopt;
    }

    return TaskContracts::result(document.object().toVariantMap(), error);
}
}
