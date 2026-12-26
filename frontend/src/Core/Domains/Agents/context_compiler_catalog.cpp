#include "context_compiler_catalog.h"

#include <QRegularExpression>

#include "agent_schemas.h"
#include "Core/core_error.h"

#include <algorithm>
#include <QHash>
#include <QList>
#include <QStringList>
#include <cmath>

namespace
{
struct IntegerField
{
    QString key;
    qint64 minimum;
    qint64 maximum;
    bool hasDefault = false;
};

struct EnumField
{
    QString key;
    QStringList options;
    bool hasDefault = false;
};

// A short identifier, such as a model id. Empty is allowed when optional.
struct TextField
{
    QString key;
    int maximumLength;
    bool hasDefault = false;
};

enum class Refinement
{
    ReserveBelowTotal,         // "Response token reserve must be smaller than total tokens."
    AutoBalancedBudgets,       // superRefine used by auto-balanced v1 and v2
    KeywordOrRecencyWeight,    // keyword-recency: weights cannot both be zero
};

struct CompilerSchema
{
    QString id;
    int version;
    QList<IntegerField> integers;
    QList<EnumField> enums;
    QList<Refinement> refinements;
    QList<TextField> texts = {};
};

const QList<CompilerSchema> &schemas()
{
    static const IntegerField totalTokens{QStringLiteral("totalTokens"), 1000, 200000};
    static const IntegerField reserve{QStringLiteral("responseTokenReserve"), 256, 32000};
    static const EnumField searchScope{
        QStringLiteral("searchScope"), {QStringLiteral("current-chat"), QStringLiteral("all-chats")}
    };

    static const QList<CompilerSchema> list{
        {QStringLiteral("recent-history"), 1, {totalTokens, reserve}, {}, {Refinement::ReserveBelowTotal}},
        {QStringLiteral("contiguous-history"), 1, {totalTokens, reserve}, {}, {Refinement::ReserveBelowTotal}},
        {QStringLiteral("turn-pairs"), 1, {totalTokens, reserve}, {}, {Refinement::ReserveBelowTotal}},
        {QStringLiteral("keyword-recency"),
         1,
         {
             totalTokens,
             reserve,
             {QStringLiteral("recentMessageFloor"), 0, 50},
             {QStringLiteral("candidateLimit"), 1, 500},
             {QStringLiteral("keywordWeight"), 0, 100},
             {QStringLiteral("recencyWeight"), 0, 100},
         },
         {},
         {Refinement::ReserveBelowTotal, Refinement::KeywordOrRecencyWeight}},
        {QStringLiteral("auto-balanced"),
         1,
         {
             totalTokens,
             reserve,
             {QStringLiteral("recentHistoryTokens"), 256, 160000},
             {QStringLiteral("retrievalTokens"), 0, 160000},
             {QStringLiteral("retrievalResultLimit"), 1, 50},
             {QStringLiteral("minimumSearchTermLength"), 2, 20},
         },
         {searchScope},
         {Refinement::AutoBalancedBudgets}},
        {QStringLiteral("auto-balanced"),
         2,
         {
             totalTokens,
             reserve,
             {QStringLiteral("recentHistoryTokens"), 256, 160000},
             {QStringLiteral("retrievalTokens"), 0, 160000},
             {QStringLiteral("retrievalResultLimit"), 1, 50},
             {QStringLiteral("maxEvidenceItems"), 1, 20, true},
             {QStringLiteral("minimumSearchTermLength"), 2, 20},
             {QStringLiteral("minimumTermMatches"), 1, 24, true},
         },
         {searchScope},
         {Refinement::AutoBalancedBudgets}},
        // Context Assembly v3 (Core/Domains/Context). Every field but the two
        // budgets is optional; ContextCompilers::parseConfig fills defaults.
        {QStringLiteral("context-assembly"),
         3,
         {
             totalTokens,
             reserve,
             {QStringLiteral("toolResultTokens"), 500, 100000, true},
             {QStringLiteral("historyTokens"), 0, 200000, true},
             {QStringLiteral("attachmentTokens"), 0, 200000, true},
             {QStringLiteral("perFileAttachmentTokens"), 256, 100000, true},
             {QStringLiteral("libraryEvidenceTokens"), 0, 200000, true},
             {QStringLiteral("recallTokens"), 0, 200000, true},
             {QStringLiteral("maxEvidenceItems"), 1, 50, true},
             {QStringLiteral("maxExcerptsPerFile"), 1, 20, true},
             {QStringLiteral("historyFloorMessages"), 0, 20, true},
             {QStringLiteral("attachmentPriority"), 0, 100, true},
             {QStringLiteral("libraryEvidencePriority"), 0, 100, true},
             {QStringLiteral("historyPriority"), 0, 100, true},
             {QStringLiteral("recallPriority"), 0, 100, true},
             // Living Wiki (Core/Domains/Knowledge/KNOWLEDGE.md).
             {QStringLiteral("wikiTokens"), 0, 200000, true},
             {QStringLiteral("wikiPriority"), 0, 100, true},
             {QStringLiteral("maxWikiItems"), 1, 50, true},
             // Approved notes about the person (UserIntelligence/USER_INTELLIGENCE.md).
             {QStringLiteral("memoryTokens"), 0, 200000, true},
             {QStringLiteral("memoryPriority"), 0, 100, true},
             {QStringLiteral("maxMemoryItems"), 1, 50, true},
             // Persistent memory retrieval (Memory/MEMORY.md), in percent.
             {QStringLiteral("memoryMinCoverage"), 0, 100, true},
             // Hybrid retrieval (Core/Domains/Retrieval/RETRIEVAL.md), in percent.
             {QStringLiteral("lexicalWeight"), 0, 100, true},
             {QStringLiteral("semanticWeight"), 0, 100, true},
             {QStringLiteral("semanticMinSimilarity"), 0, 100, true},
         },
         {
             {QStringLiteral("recallScope"), {QStringLiteral("current-chat"), QStringLiteral("all-chats")}, true},
             {QStringLiteral("semanticRetrieval"), {QStringLiteral("auto"), QStringLiteral("off")}, true},
             {QStringLiteral("wikiRetrieval"), {QStringLiteral("auto"), QStringLiteral("off")}, true},
             {QStringLiteral("memoryRetrieval"), {QStringLiteral("auto"), QStringLiteral("off")}, true},
             // Compiler strategy (Context/context_planner.h).
             {QStringLiteral("strategy"), {QStringLiteral("static"), QStringLiteral("assisted"), QStringLiteral("adaptive")}, true},
             {QStringLiteral("memoryHistory"), {QStringLiteral("auto"), QStringLiteral("always"), QStringLiteral("never")}, true},
             // Library documents kept for history only: "auto" sets them
             // aside unless the request asks about the past.
             {QStringLiteral("historicalDocuments"), {QStringLiteral("auto"), QStringLiteral("include")}, true},
             // One bounded hop to documents that name a retrieved one, for
             // dependency questions (ContextSources::linkedEvidence).
             {QStringLiteral("linkedDocuments"), {QStringLiteral("auto"), QStringLiteral("off")}, true},
             // Which model plans retrieval (Context/context_planner.h): the
             // reply's own ("same"), a model on this computer, or OpenAI.
             {QStringLiteral("plannerProvider"), {QStringLiteral("same"), QStringLiteral("local"), QStringLiteral("openai")}, true},
             // Reranking reference candidates (Context/context_rerank.h).
             {QStringLiteral("reranker"), {QStringLiteral("deterministic"), QStringLiteral("local"), QStringLiteral("off")}, true},
             // What stands in for older messages that didn't fit, besides
             // the memories formed from them (ContextSources::conversationDigest).
             {QStringLiteral("compaction"), {QStringLiteral("digest"), QStringLiteral("memories")}, true},
         },
         {Refinement::ReserveBelowTotal},
         {
             // The planner's model id when plannerProvider isn't "same".
             {QStringLiteral("plannerModel"), 120, true},
             // The cross-encoder's model id when reranker is "local".
             {QStringLiteral("rerankerModel"), 120, true},
         }},
    };

    return list;
}

const CompilerSchema *find(const QString &id, int version)
{
    for (const CompilerSchema &schema : schemas()) {
        if (schema.id == id && schema.version == version) {
            return &schema;
        }
    }

    return nullptr;
}

QString receivedType(const QVariant &value)
{
    if (!value.isValid()) {
        return QStringLiteral("undefined");
    }

    if (AgentSchemas::isNull(value)) {
        return QStringLiteral("null");
    }

    switch (value.typeId()) {
    case QMetaType::QString:
        return QStringLiteral("string");
    case QMetaType::Bool:
        return QStringLiteral("boolean");
    case QMetaType::QVariantList:
    case QMetaType::QStringList:
        return QStringLiteral("array");
    case QMetaType::QVariantMap:
        return QStringLiteral("object");
    default:
        return AgentSchemas::isNumber(value) ? QStringLiteral("number") : QStringLiteral("object");
    }
}

QString registryKey(const QString &id, int version)
{
    return QStringLiteral("%1:v%2").arg(id).arg(version);
}
}

namespace ContextCompilerCatalog
{
bool has(const QString &id, int version)
{
    return find(id, version) != nullptr;
}

int latestVersion(const QString &id)
{
    int latest = 0;
    for (const CompilerSchema &schema : schemas()) {
        if (schema.id == id) {
            latest = std::max(latest, schema.version);
        }
    }
    return latest;
}

void validateConfig(const QString &id, int version, const QVariantMap &config)
{
    const CompilerSchema *schema = find(id, version);

    if (!schema) {
        throw CoreError(QStringLiteral("Context Compiler \"%1\" is not registered.").arg(registryKey(id, version)));
    }

    QStringList issues;
    bool fatal = false;
    QHash<QString, double> numbers;

    auto addIssue = [&issues](const QString &path, const QString &message) {
        issues.append(QStringLiteral("%1: %2").arg(path, message));
    };

    for (const IntegerField &field : schema->integers) {
        const QVariant value = config.value(field.key);

        if (!value.isValid() && field.hasDefault) {
            continue;
        }

        if (!AgentSchemas::isNumber(value)) {
            addIssue(field.key, QStringLiteral("Invalid input: expected number, received %1").arg(receivedType(value)));
            fatal = true;
            continue;
        }

        const double number = value.toDouble();

        if (std::floor(number) != number) {
            addIssue(field.key, QStringLiteral("Invalid input: expected int, received number"));
            fatal = true;
            continue;
        }

        if (number < static_cast<double>(field.minimum)) {
            addIssue(field.key, QStringLiteral("Too small: expected number to be >=%1").arg(field.minimum));
        } else if (number > static_cast<double>(field.maximum)) {
            addIssue(field.key, QStringLiteral("Too big: expected number to be <=%1").arg(field.maximum));
        }

        numbers.insert(field.key, number);
    }

    for (const EnumField &field : schema->enums) {
        const QVariant value = config.value(field.key);

        if (!value.isValid() && field.hasDefault) {
            continue;
        }

        if (!AgentSchemas::isString(value) || !field.options.contains(value.toString())) {
            QStringList quoted;

            for (const QString &option : field.options) {
                quoted.append(QStringLiteral("\"%1\"").arg(option));
            }

            addIssue(field.key, QStringLiteral("Invalid option: expected one of %1").arg(quoted.join(QLatin1Char('|'))));
            fatal = true;
        }
    }

    for (const TextField &field : schema->texts) {
        const QVariant value = config.value(field.key);

        if (!value.isValid() && field.hasDefault) {
            continue;
        }

        static const QRegularExpression identifier(QStringLiteral("^[A-Za-z0-9._:/@+-]*$"));
        if (!AgentSchemas::isString(value)) {
            addIssue(field.key, QStringLiteral("Invalid input: expected string, received %1").arg(receivedType(value)));
            fatal = true;
        } else if (value.toString().size() > field.maximumLength || !identifier.match(value.toString()).hasMatch()) {
            addIssue(field.key, QStringLiteral("Invalid identifier: letters, digits and . _ : / @ + - only, at most %1 characters").arg(field.maximumLength));
            fatal = true;
        }
    }

    if (!fatal) {
        const double total = numbers.value(QStringLiteral("totalTokens"));
        const double reserve = numbers.value(QStringLiteral("responseTokenReserve"));

        for (const Refinement refinement : schema->refinements) {
            switch (refinement) {
            case Refinement::ReserveBelowTotal:
                if (!(reserve < total)) {
                    addIssue(
                        QStringLiteral("responseTokenReserve"),
                        QStringLiteral("Response token reserve must be smaller than total tokens.")
                    );
                }
                break;
            case Refinement::KeywordOrRecencyWeight:
                if (!(numbers.value(QStringLiteral("keywordWeight")) > 0
                      || numbers.value(QStringLiteral("recencyWeight")) > 0)) {
                    addIssue(
                        QStringLiteral("keywordWeight"),
                        QStringLiteral("Keyword weight and recency weight cannot both be zero.")
                    );
                }
                break;
            case Refinement::AutoBalancedBudgets:
                if (reserve >= total) {
                    addIssue(
                        QStringLiteral("responseTokenReserve"),
                        QStringLiteral("Response token reserve must be smaller than the total token budget.")
                    );
                }

                if (numbers.value(QStringLiteral("recentHistoryTokens")) + numbers.value(QStringLiteral("retrievalTokens"))
                    > total - reserve) {
                    addIssue(
                        QStringLiteral("retrievalTokens"),
                        QStringLiteral(
                            "Recent-history and retrieval budgets cannot exceed the available provider input budget."
                        )
                    );
                }
                break;
            }
        }
    }

    if (!issues.isEmpty()) {
        throw CoreError(
            QStringLiteral("Invalid configuration for Context Compiler \"%1\". %2")
                .arg(registryKey(id, version), issues.join(QLatin1Char(' ')))
        );
    }
}

QVariantList describe()
{
    QVariantList compilers;
    for (const CompilerSchema &schema : schemas()) {
        QVariantList fields;
        for (const IntegerField &field : schema.integers) {
            fields.append(QVariantMap{
                {QStringLiteral("key"), field.key},
                {QStringLiteral("type"), QStringLiteral("integer")},
                {QStringLiteral("minimum"), field.minimum},
                {QStringLiteral("maximum"), field.maximum},
                {QStringLiteral("optional"), field.hasDefault},
            });
        }
        for (const EnumField &field : schema.enums) {
            fields.append(QVariantMap{
                {QStringLiteral("key"), field.key},
                {QStringLiteral("type"), QStringLiteral("enum")},
                {QStringLiteral("options"), field.options},
                {QStringLiteral("optional"), field.hasDefault},
            });
        }
        for (const TextField &field : schema.texts) {
            fields.append(QVariantMap{
                {QStringLiteral("key"), field.key},
                {QStringLiteral("type"), QStringLiteral("text")},
                {QStringLiteral("maximumLength"), field.maximumLength},
                {QStringLiteral("optional"), field.hasDefault},
            });
        }
        compilers.append(QVariantMap{{QStringLiteral("id"), schema.id}, {QStringLiteral("version"), schema.version}, {QStringLiteral("fields"), fields}});
    }
    return compilers;
}
}
