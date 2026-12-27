#include "Core/Domains/Lab/lab_schema.h"

#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_schemas.h"
#include "Core/Domains/Agents/context_compiler_catalog.h"
#include "Core/Domains/AI/context_compilers.h"
#include "Core/Domains/Lab/lab_evaluators.h"
#include "Core/Domains/Lab/lab_metrics.h"
#include "Core/Domains/Studio/studio_yaml.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <functional>

namespace Lab
{
namespace
{
const QString kBaseline = QStringLiteral("baseline");

QString s(const char *text)
{
    return QString::fromLatin1(text);
}

bool isNumber(const QVariant &value)
{
    return AgentSchemas::isNumber(value);
}

bool isWhole(const QVariant &value)
{
    return isNumber(value) && std::floor(value.toDouble()) == value.toDouble();
}

QVariantMap dimension(const QString &path, const QString &group, const QString &label, const QString &type, const QString &description)
{
    return {
        {QStringLiteral("path"), path},
        {QStringLiteral("group"), group},
        {QStringLiteral("label"), label},
        {QStringLiteral("type"), type},
        {QStringLiteral("description"), description},
    };
}

// Which dimension group a context config key belongs to, for discovery.
QString groupForConfigKey(const QString &key)
{
    static const QSet<QString> retrieval{QStringLiteral("lexicalWeight"), QStringLiteral("semanticWeight"), QStringLiteral("semanticMinSimilarity"),
                                         QStringLiteral("semanticRetrieval"), QStringLiteral("maxEvidenceItems"), QStringLiteral("maxExcerptsPerFile"),
                                         QStringLiteral("retrievalResultLimit"), QStringLiteral("minimumSearchTermLength"), QStringLiteral("minimumTermMatches"),
                                         QStringLiteral("candidateLimit"), QStringLiteral("keywordWeight"), QStringLiteral("recencyWeight"),
                                         QStringLiteral("libraryEvidencePriority"), QStringLiteral("wikiRetrieval")};
    static const QSet<QString> memory{QStringLiteral("memoryTokens"), QStringLiteral("memoryPriority"), QStringLiteral("maxMemoryItems"),
                                      QStringLiteral("recallTokens"), QStringLiteral("recallPriority"), QStringLiteral("recallScope"),
                                      QStringLiteral("searchScope"), QStringLiteral("historyTokens"), QStringLiteral("historyFloorMessages"),
                                      QStringLiteral("historyPriority"), QStringLiteral("recentHistoryTokens"), QStringLiteral("recentMessageFloor")};
    if (retrieval.contains(key)) {
        return QStringLiteral("retrieval");
    }
    if (memory.contains(key)) {
        return QStringLiteral("memory");
    }
    return QStringLiteral("context");
}

QString compilerKey(const QString &id, int version)
{
    return QStringLiteral("%1:%2").arg(id).arg(version);
}

// The context config fields of one compiler, by key.
QHash<QString, QVariantMap> compilerFields(const QString &id, int version)
{
    QHash<QString, QVariantMap> fields;
    for (const QVariant &item : ContextCompilerCatalog::describe()) {
        const QVariantMap compiler = item.toMap();
        if (compiler.value(QStringLiteral("id")).toString() == id && compiler.value(QStringLiteral("version")).toInt() == version) {
            for (const QVariant &field : compiler.value(QStringLiteral("fields")).toList()) {
                fields.insert(field.toMap().value(QStringLiteral("key")).toString(), field.toMap());
            }
        }
    }
    return fields;
}

QStringList allConfigKeys()
{
    QStringList keys;
    for (const QVariant &item : ContextCompilerCatalog::describe()) {
        for (const QVariant &field : item.toMap().value(QStringLiteral("fields")).toList()) {
            const QString key = field.toMap().value(QStringLiteral("key")).toString();
            if (!keys.contains(key)) {
                keys.append(key);
            }
        }
    }
    return keys;
}

QJsonValue canonical(const QVariant &value)
{
    switch (value.typeId()) {
    case QMetaType::QVariantMap: {
        const QVariantMap map = value.toMap();
        QJsonObject object;
        for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
            object.insert(it.key(), canonical(it.value()));
        }
        return object;
    }
    case QMetaType::QVariantList:
    case QMetaType::QStringList: {
        QJsonArray array;
        for (const QVariant &item : value.toList()) {
            array.append(canonical(item));
        }
        return array;
    }
    default:
        if (isWhole(value) && std::abs(value.toDouble()) < 9.0e15) {
            return QJsonValue(static_cast<qint64>(value.toDouble()));
        }
        return QJsonValue::fromVariant(value);
    }
}

class Checker
{
public:
    QList<Issue> errors;
    QList<Issue> warnings;

    void error(const QString &path, const QString &code, const QString &message, const QString &hint = {})
    {
        errors.append({path, code, message, hint});
    }
    void warn(const QString &path, const QString &code, const QString &message, const QString &hint = {})
    {
        warnings.append({path, code, message, hint});
    }

    QString text(const QVariantMap &map, const QString &key, const QString &path, int maxLength, bool required = false)
    {
        const QVariant value = map.value(key);
        if (!value.isValid() || value.isNull()) {
            if (required) {
                error(path, QStringLiteral("REQUIRED"), QStringLiteral("%1 is required.").arg(path));
            }
            return {};
        }
        if (value.typeId() != QMetaType::QString) {
            error(path, QStringLiteral("TYPE"), QStringLiteral("%1 must be text.").arg(path));
            return {};
        }
        const QString trimmed = value.toString().trimmed();
        if (required && trimmed.isEmpty()) {
            error(path, QStringLiteral("REQUIRED"), QStringLiteral("%1 can't be empty.").arg(path));
        }
        if (trimmed.size() > maxLength) {
            error(path, QStringLiteral("TOO_LONG"), QStringLiteral("%1 is longer than %2 characters.").arg(path).arg(maxLength));
        }
        return trimmed;
    }

    std::optional<qint64> whole(const QVariantMap &map, const QString &key, const QString &path, qint64 minimum, qint64 maximum)
    {
        const QVariant value = map.value(key);
        if (!value.isValid() || value.isNull()) {
            return std::nullopt;
        }
        if (!isWhole(value)) {
            error(path, QStringLiteral("TYPE"), QStringLiteral("%1 must be a whole number.").arg(path));
            return std::nullopt;
        }
        const qint64 number = static_cast<qint64>(value.toDouble());
        if (number < minimum || number > maximum) {
            error(path, QStringLiteral("RANGE"), QStringLiteral("%1 must be between %2 and %3.").arg(path).arg(minimum).arg(maximum));
            return std::nullopt;
        }
        return number;
    }

    std::optional<double> decimal(const QVariantMap &map, const QString &key, const QString &path, double minimum, double maximum)
    {
        const QVariant value = map.value(key);
        if (!value.isValid() || value.isNull()) {
            return std::nullopt;
        }
        if (!isNumber(value)) {
            error(path, QStringLiteral("TYPE"), QStringLiteral("%1 must be a number.").arg(path));
            return std::nullopt;
        }
        const double number = value.toDouble();
        if (number < minimum || number > maximum) {
            error(path, QStringLiteral("RANGE"), QStringLiteral("%1 must be between %2 and %3.").arg(path).arg(minimum).arg(maximum));
            return std::nullopt;
        }
        return number;
    }

    void unknownKeys(const QVariantMap &map, const QStringList &known, const QString &path)
    {
        for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
            if (!known.contains(it.key())) {
                error(path.isEmpty() ? it.key() : path + QLatin1Char('.') + it.key(), QStringLiteral("UNKNOWN_FIELD"),
                      QStringLiteral("\"%1\" isn't a field here.").arg(it.key()), QStringLiteral("Known fields: %1.").arg(known.join(QStringLiteral(", "))));
            }
        }
    }
};

// Validates one complete configuration (a variant). `path` prefixes issues.
void checkConfiguration(Checker &check, const QVariantMap &config, const QString &path, const QStringList &datasetHats)
{
    check.unknownKeys(config, {QStringLiteral("engine"), QStringLiteral("agent"), QStringLiteral("context"), QStringLiteral("hat"), QStringLiteral("tools")}, path);

    const QVariantMap engine = config.value(QStringLiteral("engine")).toMap();
    const QString enginePath = path + QStringLiteral(".engine");
    check.unknownKeys(engine, {QStringLiteral("provider"), QStringLiteral("model"), QStringLiteral("temperature"), QStringLiteral("maxOutputTokens"), QStringLiteral("topP"),
                               QStringLiteral("toolProfile")},
                      enginePath);
    if (engine.contains(QStringLiteral("toolProfile"))
        && !QStringList{QStringLiteral("frontier"), QStringLiteral("standard"), QStringLiteral("compact")}.contains(engine.value(QStringLiteral("toolProfile")).toString())) {
        check.error(enginePath + QStringLiteral(".toolProfile"), QStringLiteral("UNKNOWN_PROFILE"), QStringLiteral("The tool profile must be frontier, standard or compact."),
                    QStringLiteral("Leave it out to choose it from the model's name, as chats do."));
    }
    const QString provider = engine.value(QStringLiteral("provider")).toString();
    const QString model = engine.value(QStringLiteral("model")).toString();
    if (!QStringList{QStringLiteral("mock"), QStringLiteral("openai"), QStringLiteral("local")}.contains(provider)) {
        check.error(enginePath + QStringLiteral(".provider"), QStringLiteral("UNKNOWN_PROVIDER"), QStringLiteral("The provider must be mock, openai or local."),
                    QStringLiteral("mock runs the lab's scripted models and costs nothing."));
    } else if (provider == QStringLiteral("mock") && !isMockModel(model)) {
        QStringList ids;
        for (const QVariant &item : mockModels()) {
            ids.append(item.toMap().value(QStringLiteral("id")).toString());
        }
        check.error(enginePath + QStringLiteral(".model"), QStringLiteral("UNKNOWN_MODEL"), QStringLiteral("\"%1\" isn't one of the lab's scripted models.").arg(model),
                    QStringLiteral("Use one of: %1.").arg(ids.join(QStringLiteral(", "))));
    } else if (model.trimmed().isEmpty() || model.size() > 200) {
        check.error(enginePath + QStringLiteral(".model"), QStringLiteral("REQUIRED"), QStringLiteral("The engine needs a model."));
    }
    check.decimal(engine, QStringLiteral("temperature"), enginePath + QStringLiteral(".temperature"), 0, 2);
    check.whole(engine, QStringLiteral("maxOutputTokens"), enginePath + QStringLiteral(".maxOutputTokens"), 1, 128000);
    check.decimal(engine, QStringLiteral("topP"), enginePath + QStringLiteral(".topP"), 0, 1);

    const QVariantMap agent = config.value(QStringLiteral("agent")).toMap();
    const QString agentPath = path + QStringLiteral(".agent");
    check.unknownKeys(agent, {QStringLiteral("name"), QStringLiteral("role"), QStringLiteral("personality"), QStringLiteral("instructions")}, agentPath);
    check.text(agent, QStringLiteral("name"), agentPath + QStringLiteral(".name"), AgentSchemas::maximumNameLength);
    check.text(agent, QStringLiteral("role"), agentPath + QStringLiteral(".role"), AgentSchemas::maximumRoleLength);
    check.text(agent, QStringLiteral("personality"), agentPath + QStringLiteral(".personality"), AgentSchemas::maximumPersonalityLength);
    check.text(agent, QStringLiteral("instructions"), agentPath + QStringLiteral(".instructions"), AgentSchemas::maximumInstructionsLength);

    const QVariantMap context = config.value(QStringLiteral("context")).toMap();
    const QString contextPath = path + QStringLiteral(".context");
    check.unknownKeys(context, {QStringLiteral("compiler"), QStringLiteral("config")}, contextPath);
    const QVariantMap compiler = context.value(QStringLiteral("compiler")).toMap();
    const QString compilerId = compiler.value(QStringLiteral("id")).toString();
    const int compilerVersion = compiler.value(QStringLiteral("version")).toInt();
    if (!ContextCompilerCatalog::has(compilerId, compilerVersion)) {
        QStringList known;
        for (const QVariant &item : ContextCompilerCatalog::describe()) {
            known.append(compilerKey(item.toMap().value(QStringLiteral("id")).toString(), item.toMap().value(QStringLiteral("version")).toInt()));
        }
        check.error(contextPath + QStringLiteral(".compiler"), QStringLiteral("UNKNOWN_COMPILER"),
                    QStringLiteral("Context Compiler %1 isn't registered.").arg(compilerKey(compilerId, compilerVersion)),
                    QStringLiteral("Registered: %1.").arg(known.join(QStringLiteral(", "))));
    } else {
        const QVariantMap compilerConfig = context.value(QStringLiteral("config")).toMap();
        const QHash<QString, QVariantMap> fields = compilerFields(compilerId, compilerVersion);
        for (auto it = compilerConfig.constBegin(); it != compilerConfig.constEnd(); ++it) {
            if (!fields.contains(it.key())) {
                check.error(contextPath + QStringLiteral(".config.") + it.key(), QStringLiteral("NOT_FOR_COMPILER"),
                            QStringLiteral("%1 has no setting \"%2\".").arg(compilerKey(compilerId, compilerVersion), it.key()),
                            QStringLiteral("Change context.compiler as well, or remove the setting."));
            }
        }
        try {
            ContextCompilerCatalog::validateConfig(compilerId, compilerVersion, compilerConfig);
        } catch (const CoreError &error) {
            check.error(contextPath + QStringLiteral(".config"), QStringLiteral("INVALID_CONFIG"), error.message());
        }
    }

    const QVariant hat = config.value(QStringLiteral("hat"));
    const QString hatId = hat.toString();
    if (hat.isValid() && hat.typeId() != QMetaType::QString) {
        check.error(path + QStringLiteral(".hat"), QStringLiteral("TYPE"), QStringLiteral("hat must be \"case\", \"none\" or a dataset Hat id."));
    } else if (hatId != QStringLiteral("case") && hatId != QStringLiteral("none") && !datasetHats.isEmpty() && !datasetHats.contains(hatId)) {
        check.error(path + QStringLiteral(".hat"), QStringLiteral("UNKNOWN_HAT"), QStringLiteral("The dataset has no Hat \"%1\".").arg(hatId),
                    QStringLiteral("Dataset Hats: %1.").arg(datasetHats.join(QStringLiteral(", "))));
    }

    const QVariantMap tools = config.value(QStringLiteral("tools")).toMap();
    check.unknownKeys(tools, {QStringLiteral("permissions"), QStringLiteral("skills")}, path + QStringLiteral(".tools"));
    if (tools.contains(QStringLiteral("skills")) && !AgentSchemas::skills(tools.value(QStringLiteral("skills")))) {
        check.error(path + QStringLiteral(".tools.skills"), QStringLiteral("INVALID_SKILLS"),
                    QStringLiteral("tools.skills takes mode (auto, assigned or off) and assigned (skill names)."), QStringLiteral("For example {mode: off}."));
    }
    const QStringList known = AgentPolicy::permissionIds();
    for (const QVariant &permission : tools.value(QStringLiteral("permissions")).toList()) {
        if (!known.contains(permission.toString())) {
            check.error(path + QStringLiteral(".tools.permissions"), QStringLiteral("UNKNOWN_PERMISSION"),
                        QStringLiteral("\"%1\" isn't a permission.").arg(permission.toString()), QStringLiteral("Known: %1.").arg(known.join(QStringLiteral(", "))));
        }
    }
    if (tools.value(QStringLiteral("permissions")).toList().contains(AgentPolicy::libraryProposeEdits)) {
        check.error(path + QStringLiteral(".tools.permissions"), QStringLiteral("MUTATION_NOT_ALLOWED"),
                    QStringLiteral("Experiments can't propose edits to Libraries."), QStringLiteral("Remove library.propose_edits."));
    }
}

// Whether a dotted path may be changed by a candidate.
bool changeablePath(const QString &path)
{
    static const QStringList fixed{
        QStringLiteral("engine.provider"), QStringLiteral("engine.model"), QStringLiteral("engine.temperature"), QStringLiteral("engine.maxOutputTokens"),
        QStringLiteral("engine.topP"), QStringLiteral("agent.name"), QStringLiteral("agent.role"), QStringLiteral("agent.personality"),
        QStringLiteral("agent.instructions"), QStringLiteral("context.compiler"), QStringLiteral("context.compiler.id"),
        QStringLiteral("context.compiler.version"), QStringLiteral("context.config"), QStringLiteral("hat"), QStringLiteral("tools.permissions"),
        QStringLiteral("engine.toolProfile"), QStringLiteral("tools.skills"), QStringLiteral("tools.skills.mode"), QStringLiteral("tools.skills.assigned"),
        QStringLiteral("engine"), QStringLiteral("agent"), QStringLiteral("context"), QStringLiteral("tools"),
    };
    if (fixed.contains(path)) {
        return true;
    }
    if (path.startsWith(QStringLiteral("context.config."))) {
        return allConfigKeys().contains(path.mid(15));
    }
    return false;
}

QString changeLabel(const QString &path, const QVariant &value)
{
    // libraryEvidenceTokens -> Library evidence tokens
    QString leaf = path.section(QLatin1Char('.'), -1);
    leaf.replace(QRegularExpression(QStringLiteral("([a-z0-9])([A-Z])")), QStringLiteral("\\1 \\2"));
    leaf = leaf.toLower();
    if (!leaf.isEmpty()) {
        leaf[0] = leaf.at(0).toUpper();
    }
    QString text = value.typeId() == QMetaType::QVariantMap || value.typeId() == QMetaType::QVariantList
        ? QString::fromUtf8(canonicalJson(value)).left(24)
        : value.toString();
    if (text.size() > 24) {
        text = text.left(21) + QStringLiteral("...");
    }
    return QStringLiteral("%1 %2").arg(leaf, text);
}
} // namespace

QVariantMap Issue::toVariant() const
{
    QVariantMap map{{QStringLiteral("path"), path}, {QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
    if (!hint.isEmpty()) {
        map.insert(QStringLiteral("hint"), hint);
    }
    return map;
}

QVariantMap Validation::toVariant() const
{
    QVariantList e;
    QVariantList w;
    for (const Issue &issue : errors) {
        e.append(issue.toVariant());
    }
    for (const Issue &issue : warnings) {
        w.append(issue.toVariant());
    }
    return {{QStringLiteral("ok"), ok()}, {QStringLiteral("errors"), e}, {QStringLiteral("warnings"), w}, {QStringLiteral("normalized"), normalized}};
}

std::optional<QVariantMap> parseDefinition(const QString &text, Issue *error)
{
    const QString trimmed = text.trimmed();
    if (trimmed.startsWith(QLatin1Char('{'))) {
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(trimmed.toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            if (error) {
                *error = {QStringLiteral("offset:%1").arg(parseError.offset), QStringLiteral("PARSE_ERROR"),
                          QStringLiteral("The JSON doesn't parse: %1.").arg(parseError.errorString()), {}};
            }
            return std::nullopt;
        }
        return document.object().toVariantMap();
    }
    StudioYaml::Error yamlError;
    const auto parsed = StudioYaml::parse(text, &yamlError);
    if (!parsed || parsed->typeId() != QMetaType::QVariantMap) {
        if (error) {
            *error = {QStringLiteral("%1:%2").arg(yamlError.line).arg(yamlError.column), QStringLiteral("PARSE_ERROR"),
                      parsed ? QStringLiteral("An experiment is a map of fields.") : QStringLiteral("Line %1: %2").arg(yamlError.line).arg(yamlError.message), {}};
        }
        return std::nullopt;
    }
    return parsed->toMap();
}

QString writeYaml(const QVariantMap &definition)
{
    static const QStringList order{
        QStringLiteral("schema"), QStringLiteral("schemaVersion"), QStringLiteral("id"), QStringLiteral("title"), QStringLiteral("hypothesis"),
        QStringLiteral("objective"), QStringLiteral("dataset"), QStringLiteral("split"), QStringLiteral("repetitions"), QStringLiteral("seed"),
        QStringLiteral("baseline"), QStringLiteral("candidates"), QStringLiteral("sweep"), QStringLiteral("factorial"), QStringLiteral("evaluation"),
        QStringLiteral("limits"), QStringLiteral("label"), QStringLiteral("description"), QStringLiteral("changes"), QStringLiteral("engine"),
        QStringLiteral("agent"), QStringLiteral("context"), QStringLiteral("hat"), QStringLiteral("tools"), QStringLiteral("provider"),
        QStringLiteral("model"), QStringLiteral("compiler"), QStringLiteral("config"), QStringLiteral("version"),
        QStringLiteral("toolProfile"), QStringLiteral("permissions"), QStringLiteral("skills"),
    };
    return StudioYaml::write(definition, order);
}

QVariantMap defaultConfiguration()
{
    return {
        {QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("mock")}, {QStringLiteral("model"), QStringLiteral("mock-extractive")}}},
        {QStringLiteral("agent"), QVariantMap{
                                      {QStringLiteral("name"), QStringLiteral("Lab subject")},
                                      {QStringLiteral("role"), QString()},
                                      {QStringLiteral("personality"), QString()},
                                      {QStringLiteral("instructions"), QStringLiteral("Answer from the reference material. Cite the file you used. Say when you can't find something.")},
                                  }},
        {QStringLiteral("context"), QVariantMap{
                                        {QStringLiteral("compiler"), QVariantMap{{QStringLiteral("id"), QStringLiteral("context-assembly")}, {QStringLiteral("version"), 3}}},
                                        {QStringLiteral("config"), QVariantMap{{QStringLiteral("totalTokens"), 16000}, {QStringLiteral("responseTokenReserve"), 2000}}},
                                    }},
        {QStringLiteral("hat"), QStringLiteral("case")},
        {QStringLiteral("tools"), QVariantMap{{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead}}}},
    };
}

QVariantList mockModels()
{
    return {
        QVariantMap{{QStringLiteral("id"), QStringLiteral("mock-extractive")}, {QStringLiteral("role"), QStringLiteral("subject")},
                    {QStringLiteral("description"), QStringLiteral("Answers only from what it was sent: picks the best-matching sentences of the reference material and conversation, prefers current over superseded sources, cites paths, abstains when nothing matches.")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("mock-agentic")}, {QStringLiteral("role"), QStringLiteral("subject")},
                    {QStringLiteral("description"), QStringLiteral("Like mock-extractive, but calls search_library when the context doesn't answer the question, then answers from the tool result.")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("mock-verbose")}, {QStringLiteral("role"), QStringLiteral("subject")},
                    {QStringLiteral("description"), QStringLiteral("mock-extractive's answer padded with agreeable filler: longer and costlier, never more correct.")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("mock-guesser")}, {QStringLiteral("role"), QStringLiteral("subject")},
                    {QStringLiteral("description"), QStringLiteral("Never abstains: answers with its best match however weak, and ignores whether a source is superseded.")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("mock-judge")}, {QStringLiteral("role"), QStringLiteral("judge")},
                    {QStringLiteral("description"), QStringLiteral("A heuristic stand-in for a model judge: scores each rubric dimension from term overlap with the reference answer and the context. It is not a model's judgment.")}},
    };
}

bool isMockModel(const QString &model)
{
    for (const QVariant &item : mockModels()) {
        if (item.toMap().value(QStringLiteral("id")).toString() == model) {
            return true;
        }
    }
    return false;
}

QVariantList dimensionGroups()
{
    return {
        QVariantMap{{QStringLiteral("id"), QStringLiteral("engine")}, {QStringLiteral("label"), QStringLiteral("Model")}, {QStringLiteral("description"), QStringLiteral("Provider, model and generation parameters.")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("agent")}, {QStringLiteral("label"), QStringLiteral("Agent")}, {QStringLiteral("description"), QStringLiteral("System prompt and personality: the agent definition's text.")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("context")}, {QStringLiteral("label"), QStringLiteral("Context compiler")}, {QStringLiteral("description"), QStringLiteral("Which registered Context Compiler runs, its budgets and priorities.")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("retrieval")}, {QStringLiteral("label"), QStringLiteral("Retrieval")}, {QStringLiteral("description"), QStringLiteral("Keyword and semantic retrieval, ranking weights and evidence limits.")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("memory")}, {QStringLiteral("label"), QStringLiteral("Memory")}, {QStringLiteral("description"), QStringLiteral("Conversation history, recall and learned-note budgets.")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("hat")}, {QStringLiteral("label"), QStringLiteral("Hat")}, {QStringLiteral("description"), QStringLiteral("The person's Hat and communication preferences for the conversation.")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("tools")}, {QStringLiteral("label"), QStringLiteral("Tools")}, {QStringLiteral("description"), QStringLiteral("Which tools the agent is offered, by permission.")}},
    };
}

// What each compiler config key does, for the designer and `dimensions`.
static QString configDescription(const QString &key)
{
    static const QHash<QString, QString> descriptions{
        {QStringLiteral("attachmentPriority"), QStringLiteral("Rank of explicit attachments when budgets compete (higher wins).")},
        {QStringLiteral("attachmentTokens"), QStringLiteral("Token budget for files the person attached.")},
        {QStringLiteral("candidateLimit"), QStringLiteral("How many past messages are scored before choosing.")},
        {QStringLiteral("historyFloorMessages"), QStringLiteral("Recent messages always kept, whatever the budget.")},
        {QStringLiteral("historyPriority"), QStringLiteral("Rank of conversation history when budgets compete.")},
        {QStringLiteral("historyTokens"), QStringLiteral("Token budget for conversation history.")},
        {QStringLiteral("keywordWeight"), QStringLiteral("Weight of keyword overlap against recency (0-100).")},
        {QStringLiteral("lexicalWeight"), QStringLiteral("Weight of keyword matches in hybrid retrieval.")},
        {QStringLiteral("libraryEvidencePriority"), QStringLiteral("Rank of library evidence when budgets compete.")},
        {QStringLiteral("libraryEvidenceTokens"), QStringLiteral("Token budget for library excerpts (retrieved evidence).")},
        {QStringLiteral("maxEvidenceItems"), QStringLiteral("The most library excerpts sent.")},
        {QStringLiteral("maxExcerptsPerFile"), QStringLiteral("The most excerpts taken from one file.")},
        {QStringLiteral("maxMemoryItems"), QStringLiteral("The most memory items sent.")},
        {QStringLiteral("maxWikiItems"), QStringLiteral("The most wiki pages sent.")},
        {QStringLiteral("memoryPriority"), QStringLiteral("Rank of memory when budgets compete.")},
        {QStringLiteral("memoryTokens"), QStringLiteral("Token budget for memory.")},
        {QStringLiteral("minimumSearchTermLength"), QStringLiteral("Shortest word used as a search term.")},
        {QStringLiteral("minimumTermMatches"), QStringLiteral("Search terms an excerpt must match to count.")},
        {QStringLiteral("perFileAttachmentTokens"), QStringLiteral("Token cap for any one attached file.")},
        {QStringLiteral("recallPriority"), QStringLiteral("Rank of recalled past conversations when budgets compete.")},
        {QStringLiteral("recallScope"), QStringLiteral("Which past conversations recall may search.")},
        {QStringLiteral("recallTokens"), QStringLiteral("Token budget for recalled conversations.")},
        {QStringLiteral("recencyWeight"), QStringLiteral("Weight of recency against keyword overlap (0-100).")},
        {QStringLiteral("recentHistoryTokens"), QStringLiteral("Token budget for the most recent messages.")},
        {QStringLiteral("recentMessageFloor"), QStringLiteral("Recent messages always kept.")},
        {QStringLiteral("responseTokenReserve"), QStringLiteral("Tokens held back for the reply.")},
        {QStringLiteral("retrievalResultLimit"), QStringLiteral("The most retrieval results sent.")},
        {QStringLiteral("retrievalTokens"), QStringLiteral("Token budget for retrieval results.")},
        {QStringLiteral("searchScope"), QStringLiteral("Where retrieval searches.")},
        {QStringLiteral("semanticMinSimilarity"), QStringLiteral("Lowest semantic similarity (0-100) an excerpt needs.")},
        {QStringLiteral("semanticRetrieval"), QStringLiteral("Use embeddings in retrieval (auto) or keywords only (off).")},
        {QStringLiteral("semanticWeight"), QStringLiteral("Weight of semantic similarity in hybrid retrieval.")},
        {QStringLiteral("toolResultTokens"), QStringLiteral("Token budget for tool results in the turn.")},
        {QStringLiteral("totalTokens"), QStringLiteral("The whole context window the compiler fills.")},
        {QStringLiteral("wikiPriority"), QStringLiteral("Rank of wiki pages when budgets compete.")},
        {QStringLiteral("wikiRetrieval"), QStringLiteral("Whether wiki pages are retrieved.")},
        {QStringLiteral("wikiTokens"), QStringLiteral("Token budget for wiki pages.")},
    };
    return descriptions.value(key);
}

QVariantList dimensions()
{
    QVariantList list;
    QVariantList providers{QStringLiteral("mock"), QStringLiteral("openai"), QStringLiteral("local")};
    QVariantMap provider = dimension(QStringLiteral("engine.provider"), QStringLiteral("engine"), QStringLiteral("Provider"), QStringLiteral("enum"),
                                     QStringLiteral("mock is free and scripted; openai bills and needs an authorized budget; local uses a local model server."));
    provider.insert(QStringLiteral("options"), providers);
    provider.insert(QStringLiteral("default"), QStringLiteral("mock"));
    list.append(provider);
    QVariantMap model = dimension(QStringLiteral("engine.model"), QStringLiteral("engine"), QStringLiteral("Model"), QStringLiteral("string"),
                                  QStringLiteral("With provider mock, one of the scripted models; otherwise the provider's model id."));
    QVariantList mockIds;
    for (const QVariant &item : mockModels()) {
        if (item.toMap().value(QStringLiteral("role")).toString() == QStringLiteral("subject")) {
            mockIds.append(item.toMap().value(QStringLiteral("id")));
        }
    }
    model.insert(QStringLiteral("options"), mockIds);
    model.insert(QStringLiteral("default"), QStringLiteral("mock-extractive"));
    list.append(model);
    const auto number = [&list](const QString &path, const QString &label, double minimum, double maximum, const QString &type, const QString &description) {
        QVariantMap entry = dimension(path, QStringLiteral("engine"), label, type, description);
        entry.insert(QStringLiteral("minimum"), minimum);
        entry.insert(QStringLiteral("maximum"), maximum);
        list.append(entry);
    };
    number(QStringLiteral("engine.temperature"), QStringLiteral("Temperature"), 0, 2, QStringLiteral("number"), QStringLiteral("Sampling temperature (the scripted models ignore it)."));
    number(QStringLiteral("engine.maxOutputTokens"), QStringLiteral("Max output tokens"), 1, 128000, QStringLiteral("integer"), QStringLiteral("The most the model may write per request."));
    number(QStringLiteral("engine.topP"), QStringLiteral("Top p"), 0, 1, QStringLiteral("number"), QStringLiteral("Nucleus sampling (the scripted models ignore it)."));

    list.append(dimension(QStringLiteral("agent.instructions"), QStringLiteral("agent"), QStringLiteral("Instructions"), QStringLiteral("text"),
                          QStringLiteral("How the agent works: goals, rules, answer shape (the system prompt's agent part).")));
    list.append(dimension(QStringLiteral("agent.personality"), QStringLiteral("agent"), QStringLiteral("Personality"), QStringLiteral("text"),
                          QStringLiteral("Who the agent is. A line `Signature: <phrase>` is a character marker the scripted models and evaluators recognise.")));
    list.append(dimension(QStringLiteral("agent.role"), QStringLiteral("agent"), QStringLiteral("Role"), QStringLiteral("string"), QStringLiteral("One line: what the agent is for.")));

    QVariantList compilers;
    for (const QVariant &item : ContextCompilerCatalog::describe()) {
        compilers.append(QVariantMap{{QStringLiteral("id"), item.toMap().value(QStringLiteral("id"))}, {QStringLiteral("version"), item.toMap().value(QStringLiteral("version"))}});
    }
    QVariantMap compiler = dimension(QStringLiteral("context.compiler"), QStringLiteral("context"), QStringLiteral("Context compiler"), QStringLiteral("compiler"),
                                     QStringLiteral("A registered Context Compiler {id, version}. Its config fields are listed below with appliesTo."));
    compiler.insert(QStringLiteral("options"), compilers);
    compiler.insert(QStringLiteral("default"), QVariantMap{{QStringLiteral("id"), QStringLiteral("context-assembly")}, {QStringLiteral("version"), 3}});
    list.append(compiler);

    // One entry per config key, merged across compilers.
    QMap<QString, QVariantMap> configEntries;
    for (const QVariant &item : ContextCompilerCatalog::describe()) {
        const QVariantMap descriptor = item.toMap();
        const QString key = compilerKey(descriptor.value(QStringLiteral("id")).toString(), descriptor.value(QStringLiteral("version")).toInt());
        QVariantMap defaults;
        try {
            defaults = ContextCompilers::parseConfig(descriptor.value(QStringLiteral("id")).toString(), descriptor.value(QStringLiteral("version")).toInt(),
                                                     {{QStringLiteral("totalTokens"), 16000}, {QStringLiteral("responseTokenReserve"), 2000},
                                                      {QStringLiteral("recentHistoryTokens"), 4000}, {QStringLiteral("retrievalTokens"), 4000},
                                                      {QStringLiteral("retrievalResultLimit"), 8}, {QStringLiteral("minimumSearchTermLength"), 3},
                                                      {QStringLiteral("searchScope"), QStringLiteral("current-chat")}, {QStringLiteral("recentMessageFloor"), 2},
                                                      {QStringLiteral("candidateLimit"), 50}, {QStringLiteral("keywordWeight"), 50}, {QStringLiteral("recencyWeight"), 50}});
        } catch (const CoreError &) {
        }
        for (const QVariant &fieldValue : descriptor.value(QStringLiteral("fields")).toList()) {
            const QVariantMap field = fieldValue.toMap();
            const QString fieldKey = field.value(QStringLiteral("key")).toString();
            QVariantMap &entry = configEntries[fieldKey];
            if (entry.isEmpty()) {
                entry = dimension(QStringLiteral("context.config.") + fieldKey, groupForConfigKey(fieldKey), fieldKey,
                                  field.value(QStringLiteral("type")).toString(), configDescription(fieldKey));
                if (field.contains(QStringLiteral("minimum"))) {
                    entry.insert(QStringLiteral("minimum"), field.value(QStringLiteral("minimum")));
                    entry.insert(QStringLiteral("maximum"), field.value(QStringLiteral("maximum")));
                }
                if (field.contains(QStringLiteral("options"))) {
                    entry.insert(QStringLiteral("options"), field.value(QStringLiteral("options")));
                }
            }
            QVariantList applies = entry.value(QStringLiteral("appliesTo")).toList();
            applies.append(key);
            entry.insert(QStringLiteral("appliesTo"), applies);
            if (key == QStringLiteral("context-assembly:3") && defaults.contains(fieldKey)) {
                entry.insert(QStringLiteral("default"), defaults.value(fieldKey));
            }
        }
    }
    for (const QVariantMap &entry : std::as_const(configEntries)) {
        list.append(entry);
    }

    QVariantMap hat = dimension(QStringLiteral("hat"), QStringLiteral("hat"), QStringLiteral("Hat"), QStringLiteral("hat"),
                                QStringLiteral("\"case\" uses each case's Hat, \"none\" the plain default Hat, or a dataset Hat id for every case."));
    hat.insert(QStringLiteral("default"), QStringLiteral("case"));
    list.append(hat);
    QVariantMap permissions = dimension(QStringLiteral("tools.permissions"), QStringLiteral("tools"), QStringLiteral("Permissions"), QStringLiteral("permissions"),
                                        QStringLiteral("Which tools the agent is offered. library.propose_edits is refused in experiments."));
    QVariantList options;
    for (const QString &id : AgentPolicy::permissionIds()) {
        if (id != AgentPolicy::libraryProposeEdits) {
            options.append(id);
        }
    }
    permissions.insert(QStringLiteral("options"), options);
    permissions.insert(QStringLiteral("default"), QVariantList{AgentPolicy::libraryRead});
    list.append(permissions);
    QVariantMap skills = dimension(QStringLiteral("tools.skills.mode"), QStringLiteral("tools"), QStringLiteral("Skills"), QStringLiteral("enum"),
                                   QStringLiteral("auto lists the skills that match each message, assigned only tools.skills.assigned, off none (the agent editor's Skills setting)."));
    skills.insert(QStringLiteral("options"), QVariantList{QStringLiteral("auto"), QStringLiteral("assigned"), QStringLiteral("off")});
    skills.insert(QStringLiteral("default"), QStringLiteral("auto"));
    list.append(skills);
    QVariantMap profile = dimension(QStringLiteral("engine.toolProfile"), QStringLiteral("engine"), QStringLiteral("Tool profile"), QStringLiteral("enum"),
                                    QStringLiteral("How many tools and how much description the model is sent; left out, it's chosen from the model's name as in chats."));
    profile.insert(QStringLiteral("options"), QVariantList{QStringLiteral("frontier"), QStringLiteral("standard"), QStringLiteral("compact")});
    list.append(profile);
    return list;
}

QVariant valueAt(const QVariantMap &map, const QString &path)
{
    const QStringList parts = path.split(QLatin1Char('.'));
    QVariant current = map;
    for (const QString &part : parts) {
        if (current.typeId() != QMetaType::QVariantMap) {
            return {};
        }
        current = current.toMap().value(part);
    }
    return current;
}

void setValueAt(QVariantMap &map, const QString &path, const QVariant &value)
{
    const qsizetype dot = path.indexOf(QLatin1Char('.'));
    if (dot < 0) {
        map.insert(path, value);
        return;
    }
    const QString head = path.left(dot);
    QVariantMap child = map.value(head).toMap();
    setValueAt(child, path.mid(dot + 1), value);
    map.insert(head, child);
}

QVariantMap applyChanges(const QVariantMap &base, const QVariantMap &changes)
{
    QVariantMap result = base;
    // Shorter paths first, so {context.compiler: {...}, context.config.x: 1}
    // sets the compiler and then the field.
    QStringList paths = changes.keys();
    std::sort(paths.begin(), paths.end(), [](const QString &a, const QString &b) {
        const auto depth = [](const QString &p) { return p.count(QLatin1Char('.')); };
        return depth(a) == depth(b) ? a < b : depth(a) < depth(b);
    });
    for (const QString &path : paths) {
        const QVariant value = changes.value(path);
        if (path == QStringLiteral("context.compiler") || path == QStringLiteral("context.compiler.id")) {
            // A different compiler starts from its own config: carry over
            // only the two budgets every compiler shares.
            const QVariantMap oldConfig = valueAt(result, QStringLiteral("context.config")).toMap();
            QVariantMap fresh{{QStringLiteral("totalTokens"), oldConfig.value(QStringLiteral("totalTokens"), 16000)},
                              {QStringLiteral("responseTokenReserve"), oldConfig.value(QStringLiteral("responseTokenReserve"), 2000)}};
            setValueAt(result, path, value);
            setValueAt(result, QStringLiteral("context.config"), fresh);
            continue;
        }
        if (value.typeId() == QMetaType::QVariantMap && valueAt(result, path).typeId() == QMetaType::QVariantMap) {
            QVariantMap merged = valueAt(result, path).toMap();
            const QVariantMap incoming = value.toMap();
            for (auto it = incoming.constBegin(); it != incoming.constEnd(); ++it) {
                merged.insert(it.key(), it.value());
            }
            setValueAt(result, path, merged);
        } else {
            setValueAt(result, path, value);
        }
    }
    return result;
}

QByteArray canonicalJson(const QVariant &value)
{
    const QJsonValue json = canonical(value);
    if (json.isObject()) {
        return QJsonDocument(json.toObject()).toJson(QJsonDocument::Compact);
    }
    if (json.isArray()) {
        return QJsonDocument(json.toArray()).toJson(QJsonDocument::Compact);
    }
    return JsonValues::toJson(value);
}

QString canonicalHash(const QVariant &value)
{
    return QString::fromLatin1(QCryptographicHash::hash(canonicalJson(value), QCryptographicHash::Sha256).toHex());
}

bool isPaidEngine(const QVariantMap &engine)
{
    const QString provider = engine.value(QStringLiteral("provider")).toString();
    return provider != QStringLiteral("mock") && provider != QStringLiteral("local");
}

bool usesPaidProviders(const QVariantMap &normalized)
{
    for (const QVariant &variant : variants(normalized)) {
        if (isPaidEngine(variant.toMap().value(QStringLiteral("config")).toMap().value(QStringLiteral("engine")).toMap())) {
            return true;
        }
    }
    const QVariantMap judge = normalized.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("judge")).toMap();
    return judge.value(QStringLiteral("enabled")).toBool() && isPaidEngine(judge.value(QStringLiteral("engine")).toMap());
}

QString slug(const QString &text, int maximumLength)
{
    QString out;
    bool dash = false;
    for (const QChar c : text.toLower()) {
        if (c.isLetterOrNumber() && c.unicode() < 128) {
            out.append(c);
            dash = false;
        } else if (c == QLatin1Char('.') && !out.isEmpty() && !dash) {
            out.append(QLatin1Char('.'));
            dash = false;
        } else if (!out.isEmpty() && !dash) {
            out.append(QLatin1Char('-'));
            dash = true;
        }
    }
    while (out.endsWith(QLatin1Char('-')) || out.endsWith(QLatin1Char('.'))) {
        out.chop(1);
    }
    return out.left(maximumLength);
}

qint64 variantCount(const QVariantMap &normalized)
{
    // Counted without expanding, saturating just past the limit, so a
    // factorial of many large factors is refused before it is built.
    const qint64 cap = maximumVariants + 1;
    qint64 count = 1 + normalized.value(QStringLiteral("candidates")).toList().size();
    for (const QVariant &item : normalized.value(QStringLiteral("sweep")).toList()) {
        count = std::min(cap, count + item.toMap().value(QStringLiteral("values")).toList().size());
    }
    const QVariantMap factorial = normalized.value(QStringLiteral("factorial")).toMap();
    if (!factorial.isEmpty()) {
        qint64 combinations = 1;
        for (auto it = factorial.constBegin(); it != factorial.constEnd(); ++it) {
            combinations = std::min(cap, combinations * std::max<qint64>(1, it.value().toList().size()));
        }
        count = std::min(cap, count + combinations);
    }
    return std::min(cap, count);
}

QVariantList variants(const QVariantMap &normalized)
{
    if (variantCount(normalized) > maximumVariants) {
        return {}; // refused by validate(); never expanded
    }
    QVariantList list;
    const QVariantMap baseline = normalized.value(QStringLiteral("baseline")).toMap();
    const QVariantMap baseConfig = baseline.value(QStringLiteral("config")).toMap();
    const auto add = [&list](const QString &id, const QString &label, const QString &role, const QString &origin, const QString &description,
                             const QVariantMap &changes, const QVariantMap &config) {
        list.append(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("label"), label},
            {QStringLiteral("role"), role},
            {QStringLiteral("origin"), origin},
            {QStringLiteral("description"), description},
            {QStringLiteral("changes"), changes},
            {QStringLiteral("config"), config},
            {QStringLiteral("hash"), canonicalHash(config)},
        });
    };
    add(kBaseline, baseline.value(QStringLiteral("label")).toString(), kBaseline, QStringLiteral("written"),
        baseline.value(QStringLiteral("description")).toString(), {}, baseConfig);
    for (const QVariant &item : normalized.value(QStringLiteral("candidates")).toList()) {
        const QVariantMap candidate = item.toMap();
        const QVariantMap changes = candidate.value(QStringLiteral("changes")).toMap();
        add(candidate.value(QStringLiteral("id")).toString(), candidate.value(QStringLiteral("label")).toString(), QStringLiteral("candidate"),
            QStringLiteral("written"), candidate.value(QStringLiteral("description")).toString(), changes, applyChanges(baseConfig, changes));
    }
    for (const QVariant &item : normalized.value(QStringLiteral("sweep")).toList()) {
        const QVariantMap sweep = item.toMap();
        const QString parameter = sweep.value(QStringLiteral("parameter")).toString();
        for (const QVariant &value : sweep.value(QStringLiteral("values")).toList()) {
            const QVariantMap changes{{parameter, value}};
            const QString label = changeLabel(parameter, value);
            add(QStringLiteral("sweep-") + slug(label), label, QStringLiteral("candidate"), QStringLiteral("sweep"), {}, changes, applyChanges(baseConfig, changes));
        }
    }
    const QVariantMap factorial = normalized.value(QStringLiteral("factorial")).toMap();
    if (!factorial.isEmpty()) {
        QList<QVariantMap> combinations{{}};
        for (auto it = factorial.constBegin(); it != factorial.constEnd(); ++it) {
            QList<QVariantMap> next;
            for (const QVariantMap &partial : std::as_const(combinations)) {
                for (const QVariant &value : it.value().toList()) {
                    QVariantMap extended = partial;
                    extended.insert(it.key(), value);
                    next.append(extended);
                }
            }
            combinations = next;
        }
        for (const QVariantMap &changes : std::as_const(combinations)) {
            QStringList parts;
            for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
                parts.append(changeLabel(it.key(), it.value()));
            }
            const QString label = parts.join(QStringLiteral(", "));
            add(QStringLiteral("combo-") + slug(label, 60), label, QStringLiteral("candidate"), QStringLiteral("factorial"), {}, changes, applyChanges(baseConfig, changes));
        }
    }
    return list;
}

Validation validate(const QVariantMap &definition, const QVariantList &datasetCases, const QStringList &datasetHats)
{
    Checker check;
    Validation result;
    QVariantMap out;

    check.unknownKeys(definition, {QStringLiteral("schema"), QStringLiteral("schemaVersion"), QStringLiteral("id"), QStringLiteral("title"),
                                   QStringLiteral("hypothesis"), QStringLiteral("objective"), QStringLiteral("notes"), QStringLiteral("dataset"),
                                   QStringLiteral("repetitions"), QStringLiteral("seed"), QStringLiteral("baseline"), QStringLiteral("candidates"),
                                   QStringLiteral("sweep"), QStringLiteral("factorial"), QStringLiteral("evaluation"), QStringLiteral("limits"),
                                   QStringLiteral("derivedFrom"), QStringLiteral("skillCandidates")},
                      {});

    if (definition.value(QStringLiteral("schema")).toString() != experimentSchema) {
        check.error(QStringLiteral("schema"), QStringLiteral("SCHEMA"), QStringLiteral("schema must be \"%1\".").arg(experimentSchema));
    }
    if (definition.value(QStringLiteral("schemaVersion")).toInt() != experimentSchemaVersion) {
        check.error(QStringLiteral("schemaVersion"), QStringLiteral("SCHEMA_VERSION"),
                    QStringLiteral("This Archivist reads schemaVersion %1.").arg(experimentSchemaVersion));
    }
    out.insert(QStringLiteral("schema"), experimentSchema);
    out.insert(QStringLiteral("schemaVersion"), experimentSchemaVersion);

    const QString id = check.text(definition, QStringLiteral("id"), QStringLiteral("id"), 80, true);
    static const QRegularExpression idPattern(QStringLiteral("^[a-z0-9][a-z0-9.-]*$"));
    if (!id.isEmpty() && !idPattern.match(id).hasMatch()) {
        check.error(QStringLiteral("id"), QStringLiteral("ID_FORMAT"), QStringLiteral("id may use lower-case letters, digits, dots and dashes."),
                    QStringLiteral("For example: %1").arg(slug(id)));
    }
    out.insert(QStringLiteral("id"), id);
    out.insert(QStringLiteral("title"), check.text(definition, QStringLiteral("title"), QStringLiteral("title"), 200, true));
    const QString hypothesis = check.text(definition, QStringLiteral("hypothesis"), QStringLiteral("hypothesis"), 4000);
    const QString objective = check.text(definition, QStringLiteral("objective"), QStringLiteral("objective"), 4000);
    if (hypothesis.isEmpty() && objective.isEmpty()) {
        check.error(QStringLiteral("hypothesis"), QStringLiteral("REQUIRED"), QStringLiteral("Say what the experiment tests: a hypothesis or an objective."));
    }
    out.insert(QStringLiteral("hypothesis"), hypothesis);
    out.insert(QStringLiteral("objective"), objective);
    out.insert(QStringLiteral("notes"), check.text(definition, QStringLiteral("notes"), QStringLiteral("notes"), 20000));
    // A Toolsmith request's candidate skills (<lab root>/skill-candidates/<id>),
    // visible to this run's trials only; a variant still has to assign one.
    if (definition.contains(QStringLiteral("skillCandidates"))) {
        static const QRegularExpression candidateId(QStringLiteral("^[a-z0-9][a-z0-9-]{0,79}$"));
        const QString candidates = definition.value(QStringLiteral("skillCandidates")).toString();
        if (!candidateId.match(candidates).hasMatch()) {
            check.error(QStringLiteral("skillCandidates"), QStringLiteral("INVALID"), QStringLiteral("skillCandidates is a Toolsmith request id, not a path."));
        }
        out.insert(QStringLiteral("skillCandidates"), candidates);
    }
    if (definition.contains(QStringLiteral("derivedFrom"))) {
        out.insert(QStringLiteral("derivedFrom"), definition.value(QStringLiteral("derivedFrom")).toMap());
    }

    // Dataset.
    const QVariantMap dataset = definition.value(QStringLiteral("dataset")).toMap();
    check.unknownKeys(dataset, {QStringLiteral("id"), QStringLiteral("version"), QStringLiteral("split"), QStringLiteral("cases"), QStringLiteral("tags"), QStringLiteral("domains"),
                                QStringLiteral("checkpoint")},
                      QStringLiteral("dataset"));
    QVariantMap normalizedDataset;
    normalizedDataset.insert(QStringLiteral("id"), check.text(dataset, QStringLiteral("id"), QStringLiteral("dataset.id"), 80, true));
    normalizedDataset.insert(QStringLiteral("version"), check.whole(dataset, QStringLiteral("version"), QStringLiteral("dataset.version"), 1, 100000).value_or(0));
    if (!dataset.contains(QStringLiteral("version"))) {
        check.error(QStringLiteral("dataset.version"), QStringLiteral("REQUIRED"), QStringLiteral("Name the dataset version, so the experiment reruns on the same cases."));
    }
    const QString split = dataset.value(QStringLiteral("split"), QStringLiteral("dev")).toString();
    if (!QStringList{QStringLiteral("dev"), QStringLiteral("heldout"), QStringLiteral("confirm"), QStringLiteral("all")}.contains(split)) {
        check.error(QStringLiteral("dataset.split"), QStringLiteral("SPLIT"), QStringLiteral("split must be dev, heldout, confirm or all."));
    }
    normalizedDataset.insert(QStringLiteral("split"), split);
    // The timeline day a dataset with a timeline is replayed to (LAB.md,
    // "Longitudinal simulation"); its cases are the ones asked that day.
    if (dataset.contains(QStringLiteral("checkpoint"))) {
        normalizedDataset.insert(QStringLiteral("checkpoint"), check.whole(dataset, QStringLiteral("checkpoint"), QStringLiteral("dataset.checkpoint"), 1, 3650).value_or(0));
    }
    for (const QString &key : {QStringLiteral("cases"), QStringLiteral("tags"), QStringLiteral("domains")}) {
        QStringList values;
        for (const QVariant &value : dataset.value(key).toList()) {
            values.append(value.toString());
        }
        normalizedDataset.insert(key, values);
    }
    if (!datasetCases.isEmpty()) {
        QSet<QString> caseIds;
        for (const QVariant &item : datasetCases) {
            caseIds.insert(item.toMap().value(QStringLiteral("id")).toString());
        }
        for (const QString &caseId : normalizedDataset.value(QStringLiteral("cases")).toStringList()) {
            if (!caseIds.contains(caseId)) {
                check.error(QStringLiteral("dataset.cases"), QStringLiteral("UNKNOWN_CASE"), QStringLiteral("The dataset has no case \"%1\".").arg(caseId));
            }
        }
    }
    out.insert(QStringLiteral("dataset"), normalizedDataset);

    const qint64 repetitions = check.whole(definition, QStringLiteral("repetitions"), QStringLiteral("repetitions"), 1, maximumRepetitions).value_or(1);
    out.insert(QStringLiteral("repetitions"), repetitions);
    out.insert(QStringLiteral("seed"), check.whole(definition, QStringLiteral("seed"), QStringLiteral("seed"), 0, 4294967295LL).value_or(1));

    // Baseline: config fields directly under it, over the defaults.
    const QVariantMap baseline = definition.value(QStringLiteral("baseline")).toMap();
    check.unknownKeys(baseline, {QStringLiteral("label"), QStringLiteral("description"), QStringLiteral("engine"), QStringLiteral("agent"),
                                 QStringLiteral("context"), QStringLiteral("hat"), QStringLiteral("tools")},
                      QStringLiteral("baseline"));
    QVariantMap baseConfig = defaultConfiguration();
    for (const QString &key : {QStringLiteral("engine"), QStringLiteral("agent"), QStringLiteral("context"), QStringLiteral("tools")}) {
        if (baseline.contains(key)) {
            if (key == QStringLiteral("context") && baseline.value(key).toMap().contains(QStringLiteral("compiler"))) {
                // A named compiler replaces the default config entirely.
                baseConfig.insert(key, QVariantMap{{QStringLiteral("compiler"), baseline.value(key).toMap().value(QStringLiteral("compiler"))},
                                                   {QStringLiteral("config"), baseline.value(key).toMap().value(QStringLiteral("config"))}});
            } else {
                baseConfig = applyChanges(baseConfig, {{key, baseline.value(key)}});
            }
        }
    }
    if (baseline.contains(QStringLiteral("hat"))) {
        baseConfig.insert(QStringLiteral("hat"), baseline.value(QStringLiteral("hat")));
    }
    checkConfiguration(check, baseConfig, QStringLiteral("baseline"), datasetHats);
    out.insert(QStringLiteral("baseline"), QVariantMap{
                                               {QStringLiteral("label"), baseline.value(QStringLiteral("label"), QStringLiteral("Baseline")).toString()},
                                               {QStringLiteral("description"), baseline.value(QStringLiteral("description")).toString()},
                                               {QStringLiteral("config"), baseConfig},
                                           });

    // Candidates.
    QVariantList candidates;
    QSet<QString> ids{kBaseline};
    const QVariantList written = definition.value(QStringLiteral("candidates")).toList();
    for (qsizetype index = 0; index < written.size(); ++index) {
        const QString path = QStringLiteral("candidates[%1]").arg(index);
        const QVariantMap candidate = written.at(index).toMap();
        check.unknownKeys(candidate, {QStringLiteral("id"), QStringLiteral("label"), QStringLiteral("description"), QStringLiteral("changes")}, path);
        const QString label = candidate.value(QStringLiteral("label")).toString().trimmed();
        QString candidateId = candidate.value(QStringLiteral("id")).toString().trimmed();
        if (candidateId.isEmpty()) {
            candidateId = slug(label.isEmpty() ? QStringLiteral("candidate-%1").arg(index + 1) : label);
        }
        if (!idPattern.match(candidateId).hasMatch()) {
            check.error(path + QStringLiteral(".id"), QStringLiteral("ID_FORMAT"), QStringLiteral("Candidate ids use lower-case letters, digits, dots and dashes."));
        }
        if (ids.contains(candidateId)) {
            check.error(path + QStringLiteral(".id"), QStringLiteral("DUPLICATE_ID"), QStringLiteral("Two variants are called \"%1\".").arg(candidateId));
        }
        ids.insert(candidateId);
        const QVariantMap changes = candidate.value(QStringLiteral("changes")).toMap();
        if (changes.isEmpty()) {
            check.error(path + QStringLiteral(".changes"), QStringLiteral("NO_CHANGES"), QStringLiteral("A candidate must change something about the baseline."),
                        QStringLiteral("For example: changes: {context.config.libraryEvidenceTokens: 12000}"));
        }
        for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
            if (it.key().startsWith(QStringLiteral("evaluation")) || it.key().startsWith(QStringLiteral("limits")) || it.key().startsWith(QStringLiteral("dataset"))) {
                check.error(path + QStringLiteral(".changes.") + it.key(), QStringLiteral("CANDIDATE_CANNOT_CHANGE_EVALUATION"),
                            QStringLiteral("A candidate can't change the evaluation, the dataset or the limits."),
                            QStringLiteral("Every variant is judged by the same criteria; change them for the whole experiment."));
            } else if (!changeablePath(it.key())) {
                check.error(path + QStringLiteral(".changes.") + it.key(), QStringLiteral("UNKNOWN_DIMENSION"),
                            QStringLiteral("\"%1\" isn't an experiment dimension.").arg(it.key()), QStringLiteral("List them with `archivist-lab dimensions`."));
            }
        }
        candidates.append(QVariantMap{{QStringLiteral("id"), candidateId},
                                      {QStringLiteral("label"), label.isEmpty() ? candidateId : label},
                                      {QStringLiteral("description"), candidate.value(QStringLiteral("description")).toString()},
                                      {QStringLiteral("changes"), changes}});
    }
    out.insert(QStringLiteral("candidates"), candidates);

    QVariantList sweeps;
    QVariant sweepValue = definition.value(QStringLiteral("sweep"));
    if (sweepValue.typeId() == QMetaType::QVariantMap) {
        sweepValue = QVariantList{sweepValue};
    }
    const QVariantList sweepList = sweepValue.toList();
    for (qsizetype index = 0; index < sweepList.size(); ++index) {
        const QString path = QStringLiteral("sweep[%1]").arg(index);
        const QVariantMap sweep = sweepList.at(index).toMap();
        check.unknownKeys(sweep, {QStringLiteral("parameter"), QStringLiteral("values")}, path);
        const QString parameter = sweep.value(QStringLiteral("parameter")).toString();
        if (!changeablePath(parameter)) {
            check.error(path + QStringLiteral(".parameter"), QStringLiteral("UNKNOWN_DIMENSION"), QStringLiteral("\"%1\" isn't an experiment dimension.").arg(parameter));
        }
        if (sweep.value(QStringLiteral("values")).toList().isEmpty()) {
            check.error(path + QStringLiteral(".values"), QStringLiteral("REQUIRED"), QStringLiteral("A sweep needs values."));
        }
        sweeps.append(QVariantMap{{QStringLiteral("parameter"), parameter}, {QStringLiteral("values"), sweep.value(QStringLiteral("values")).toList()}});
    }
    out.insert(QStringLiteral("sweep"), sweeps);

    const QVariantMap factorial = definition.value(QStringLiteral("factorial")).toMap();
    for (auto it = factorial.constBegin(); it != factorial.constEnd(); ++it) {
        if (!changeablePath(it.key())) {
            check.error(QStringLiteral("factorial.") + it.key(), QStringLiteral("UNKNOWN_DIMENSION"), QStringLiteral("\"%1\" isn't an experiment dimension.").arg(it.key()));
        }
        if (it.value().toList().isEmpty()) {
            check.error(QStringLiteral("factorial.") + it.key(), QStringLiteral("REQUIRED"), QStringLiteral("Each factor needs a list of values."));
        }
    }
    out.insert(QStringLiteral("factorial"), factorial);

    // Evaluation.
    const QVariantMap evaluation = definition.value(QStringLiteral("evaluation")).toMap();
    check.unknownKeys(evaluation, {QStringLiteral("evaluators"), QStringLiteral("judge"), QStringLiteral("primaryMetric"), QStringLiteral("gates"), QStringLiteral("human")},
                      QStringLiteral("evaluation"));
    QStringList evaluatorIds;
    for (const QVariant &value : evaluation.value(QStringLiteral("evaluators")).toList()) {
        evaluatorIds.append(value.toString());
    }
    if (evaluatorIds.isEmpty()) {
        evaluatorIds = defaultEvaluatorIds();
    }
    // The mandatory gates (no leaks, no budget breach) need their evaluators,
    // whatever the definition lists: an experiment can't switch them off.
    for (const QString &required : {QStringLiteral("privacy-isolation"), QStringLiteral("token-budget")}) {
        if (!evaluatorIds.contains(required)) {
            evaluatorIds.append(required);
        }
    }
    for (const QString &evaluatorId : std::as_const(evaluatorIds)) {
        if (!Lab::evaluator(evaluatorId)) {
            check.error(QStringLiteral("evaluation.evaluators"), QStringLiteral("UNKNOWN_EVALUATOR"), QStringLiteral("\"%1\" isn't an evaluator.").arg(evaluatorId),
                        QStringLiteral("List them with `archivist-lab capabilities`."));
        }
    }
    const QVariantMap judge = evaluation.value(QStringLiteral("judge")).toMap();
    check.unknownKeys(judge, {QStringLiteral("enabled"), QStringLiteral("engine"), QStringLiteral("dimensions"), QStringLiteral("pairwise")}, QStringLiteral("evaluation.judge"));
    QVariantMap normalizedJudge{{QStringLiteral("enabled"), judge.value(QStringLiteral("enabled"), false).toBool()},
                                {QStringLiteral("pairwise"), judge.value(QStringLiteral("pairwise"), false).toBool()}};
    QVariantMap judgeEngine = judge.value(QStringLiteral("engine")).toMap();
    if (judgeEngine.isEmpty()) {
        judgeEngine = {{QStringLiteral("provider"), QStringLiteral("mock")}, {QStringLiteral("model"), QStringLiteral("mock-judge")}};
    }
    normalizedJudge.insert(QStringLiteral("engine"), judgeEngine);
    if (normalizedJudge.value(QStringLiteral("enabled")).toBool()) {
        const QString judgeProvider = judgeEngine.value(QStringLiteral("provider")).toString();
        if (judgeProvider == QStringLiteral("mock") && judgeEngine.value(QStringLiteral("model")).toString() != QStringLiteral("mock-judge")) {
            check.error(QStringLiteral("evaluation.judge.engine.model"), QStringLiteral("UNKNOWN_MODEL"), QStringLiteral("The scripted judge is mock-judge."));
        } else if (!QStringList{QStringLiteral("mock"), QStringLiteral("openai"), QStringLiteral("local")}.contains(judgeProvider)) {
            check.error(QStringLiteral("evaluation.judge.engine.provider"), QStringLiteral("UNKNOWN_PROVIDER"), QStringLiteral("The judge's provider must be mock, openai or local."));
        }
    }
    QStringList judgeDims;
    for (const QVariant &value : judge.value(QStringLiteral("dimensions")).toList()) {
        judgeDims.append(value.toString());
    }
    if (judgeDims.isEmpty()) {
        judgeDims = defaultJudgeDimensions();
    }
    QStringList knownDims;
    for (const QVariant &item : judgeDimensions()) {
        knownDims.append(item.toMap().value(QStringLiteral("id")).toString());
    }
    for (const QString &dim : std::as_const(judgeDims)) {
        if (!knownDims.contains(dim)) {
            check.error(QStringLiteral("evaluation.judge.dimensions"), QStringLiteral("UNKNOWN_DIMENSION"), QStringLiteral("\"%1\" isn't a judge dimension.").arg(dim),
                        QStringLiteral("Known: %1.").arg(knownDims.join(QStringLiteral(", "))));
        }
    }
    normalizedJudge.insert(QStringLiteral("dimensions"), judgeDims);
    const QString primary = evaluation.value(QStringLiteral("primaryMetric"), QStringLiteral("quality.correctness")).toString();
    if (!metric(primary)) {
        check.error(QStringLiteral("evaluation.primaryMetric"), QStringLiteral("UNKNOWN_METRIC"), QStringLiteral("\"%1\" isn't a metric.").arg(primary));
    }
    QVariantList gates = evaluation.contains(QStringLiteral("gates")) ? evaluation.value(QStringLiteral("gates")).toList() : defaultGates();
    for (qsizetype index = 0; index < gates.size(); ++index) {
        const QVariantMap gate = gates.at(index).toMap();
        const QString path = QStringLiteral("evaluation.gates[%1]").arg(index);
        check.unknownKeys(gate, {QStringLiteral("metric"), QStringLiteral("op"), QStringLiteral("value"), QStringLiteral("label")}, path);
        if (!metric(gate.value(QStringLiteral("metric")).toString())) {
            check.error(path + QStringLiteral(".metric"), QStringLiteral("UNKNOWN_METRIC"), QStringLiteral("\"%1\" isn't a metric.").arg(gate.value(QStringLiteral("metric")).toString()));
        }
        if (!QStringList{QStringLiteral("max"), QStringLiteral("min"), QStringLiteral("maxRegression")}.contains(gate.value(QStringLiteral("op")).toString())) {
            check.error(path + QStringLiteral(".op"), QStringLiteral("GATE_OP"), QStringLiteral("op must be max, min or maxRegression."));
        }
        if (!isNumber(gate.value(QStringLiteral("value")))) {
            check.error(path + QStringLiteral(".value"), QStringLiteral("TYPE"), QStringLiteral("A gate's value is a number."));
        }
    }
    out.insert(QStringLiteral("evaluation"), QVariantMap{
                                                 {QStringLiteral("evaluators"), evaluatorIds},
                                                 {QStringLiteral("judge"), normalizedJudge},
                                                 {QStringLiteral("primaryMetric"), primary},
                                                 {QStringLiteral("gates"), gates},
                                                 {QStringLiteral("human"), evaluation.value(QStringLiteral("human"), true).toBool()},
                                             });

    // Limits: explicit, enforced outside the model, by the gateway and the engine.
    const QVariantMap limits = definition.value(QStringLiteral("limits")).toMap();
    check.unknownKeys(limits, {QStringLiteral("maxRequests"), QStringLiteral("maxConcurrent"), QStringLiteral("maxSpendUsd"), QStringLiteral("maxTokens"),
                               QStringLiteral("maxRuntimeSeconds"), QStringLiteral("maxRepetitions")},
                      QStringLiteral("limits"));
    QVariantMap normalizedLimits{
        {QStringLiteral("maxRequests"), check.whole(limits, QStringLiteral("maxRequests"), QStringLiteral("limits.maxRequests"), 1, 100000).value_or(1000)},
        {QStringLiteral("maxConcurrent"), check.whole(limits, QStringLiteral("maxConcurrent"), QStringLiteral("limits.maxConcurrent"), 1, maximumConcurrency).value_or(2)},
        {QStringLiteral("maxSpendUsd"), check.decimal(limits, QStringLiteral("maxSpendUsd"), QStringLiteral("limits.maxSpendUsd"), 0, 1000).value_or(0.0)},
        {QStringLiteral("maxTokens"), check.whole(limits, QStringLiteral("maxTokens"), QStringLiteral("limits.maxTokens"), 1000, 100000000).value_or(5000000)},
        {QStringLiteral("maxRuntimeSeconds"), check.whole(limits, QStringLiteral("maxRuntimeSeconds"), QStringLiteral("limits.maxRuntimeSeconds"), 10, 86400).value_or(1800)},
        {QStringLiteral("maxRepetitions"), check.whole(limits, QStringLiteral("maxRepetitions"), QStringLiteral("limits.maxRepetitions"), 1, maximumRepetitions).value_or(10)},
    };
    if (repetitions > normalizedLimits.value(QStringLiteral("maxRepetitions")).toLongLong()) {
        check.error(QStringLiteral("repetitions"), QStringLiteral("OVER_LIMIT"), QStringLiteral("repetitions is above limits.maxRepetitions."));
    }
    out.insert(QStringLiteral("limits"), normalizedLimits);

    result.normalized = out;
    if (check.errors.isEmpty() && variantCount(out) > maximumVariants) {
        check.error(out.value(QStringLiteral("factorial")).toMap().isEmpty() ? QStringLiteral("sweep") : QStringLiteral("factorial"), QStringLiteral("TOO_MANY_VARIANTS"),
                    QStringLiteral("More than %1 variants (the baseline, the candidates, every sweep value and every factorial combination).").arg(maximumVariants),
                    QStringLiteral("Narrow the sweep or the factorial: a factorial's size is the product of its factors' value counts."));
    }
    if (check.errors.isEmpty()) {
        const QVariantList all = variants(out);
        if (all.size() < 2) {
            check.warn(QStringLiteral("candidates"), QStringLiteral("NO_CANDIDATES"), QStringLiteral("Only the baseline: the run measures it but compares nothing."));
        }
        QSet<QString> variantIds;
        QHash<QString, QString> hashes;
        for (qsizetype index = 0; index < all.size(); ++index) {
            const QVariantMap variant = all.at(index).toMap();
            const QString variantId = variant.value(QStringLiteral("id")).toString();
            if (variantIds.contains(variantId)) {
                check.error(QStringLiteral("candidates"), QStringLiteral("DUPLICATE_ID"), QStringLiteral("Two variants are called \"%1\".").arg(variantId));
            }
            variantIds.insert(variantId);
            if (index > 0) {
                checkConfiguration(check, variant.value(QStringLiteral("config")).toMap(), QStringLiteral("variants.") + variantId, datasetHats);
            }
            const QString hash = variant.value(QStringLiteral("hash")).toString();
            if (hashes.contains(hash)) {
                check.warn(QStringLiteral("variants.") + variantId, QStringLiteral("SAME_AS_OTHER"),
                           QStringLiteral("\"%1\" runs exactly what \"%2\" runs.").arg(variantId, hashes.value(hash)));
            }
            hashes.insert(hash, variantId);
        }
        if (usesPaidProviders(out) && normalizedLimits.value(QStringLiteral("maxSpendUsd")).toDouble() <= 0) {
            check.error(QStringLiteral("limits.maxSpendUsd"), QStringLiteral("PAID_NEEDS_BUDGET"),
                        QStringLiteral("A variant or the judge uses a paid provider, and limits.maxSpendUsd is 0."),
                        QStringLiteral("Set a spending limit; a person must also allow paid requests when the run starts."));
        }
    }
    result.errors = check.errors;
    result.warnings = check.warnings;
    return result;
}
}
