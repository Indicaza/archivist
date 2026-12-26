#include "Core/Domains/Lab/lab_trial.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_runtime.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Lab/lab_gateway.h"
#include "Core/Domains/Lab/lab_mock_models.h"
#include "Core/Domains/Models/model_prices.h"
#include "Core/Domains/UserIntelligence/user_hats.h"
#include "Core/core_error.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QSet>

namespace Lab
{
namespace
{
// Scripted models cost nothing; their cost is estimated at this reference
// price so efficiency differences show in money too (marked "estimated").
constexpr qint64 referenceInputMicrosPerMillion = 400'000;
constexpr qint64 referenceOutputMicrosPerMillion = 1'600'000;
constexpr int maximumStoredBodyCharacters = 400'000;

struct Registered
{
    QString engineProvider;
    AIProvider::OpenAIConfig engine;
    AIProvider::OpenAIConfig mock;
};

QMutex &registryMutex()
{
    static QMutex mutex;
    return mutex;
}

QHash<QString, Registered> &registry()
{
    static QHash<QString, Registered> trials;
    return trials;
}

AIProvider::OpenAIConfig unreachable()
{
    AIProvider::OpenAIConfig config;
    config.apiKey = QStringLiteral("lab-unregistered");
    config.baseUrl = QUrl(QStringLiteral("http://127.0.0.1:9/v1"));
    config.resendUnanswered = false;
    return config;
}

QString contentText(const QJsonValue &content)
{
    if (content.isString()) {
        return content.toString();
    }
    QStringList parts;
    for (const QJsonValue &part : content.toArray()) {
        const QJsonObject object = part.toObject();
        parts.append(object.value(QStringLiteral("text")).toString());
    }
    return parts.join(QLatin1Char('\n'));
}

// SHA-256 of a request's standing instructions (Responses `instructions`,
// or the chat request's system messages), so two runs can be seen to send
// the same prompt without comparing whole bodies. Null when there are none.
QVariant instructionsHash(const QJsonObject &body)
{
    QByteArray text = body.value(QStringLiteral("instructions")).toString().toUtf8();
    for (const QJsonValue &message : body.value(QStringLiteral("messages")).toArray()) {
        const QJsonObject object = message.toObject();
        if (object.value(QStringLiteral("role")).toString() == QStringLiteral("system") || object.value(QStringLiteral("role")).toString() == QStringLiteral("developer")) {
            const QJsonValue content = object.value(QStringLiteral("content"));
            text += content.isString() ? content.toString().toUtf8() : QJsonDocument(content.toArray()).toJson(QJsonDocument::Compact);
            text += '\n';
        }
    }
    if (text.isEmpty()) {
        return {};
    }
    return QString::fromLatin1(QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex());
}

QString trimmedBody(const QJsonObject &body)
{
    return QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact));
}
} // namespace

namespace Connections
{
void install()
{
    static bool installed = false;
    if (installed) {
        return;
    }
    installed = true;
    AIProvider::setConnectionOverride([](const QString &provider, const QString &databasePath) -> std::optional<AIProvider::OpenAIConfig> {
        QMutexLocker locker(&registryMutex());
        const auto it = registry().constFind(QDir::cleanPath(databasePath));
        if (it == registry().constEnd()) {
            return unreachable();
        }
        return provider == it->engineProvider ? it->engine : it->mock;
    });
}

void registerTrial(const QString &databasePath, const QString &engineProvider, const AIProvider::OpenAIConfig &engine, const AIProvider::OpenAIConfig &mock)
{
    QMutexLocker locker(&registryMutex());
    registry().insert(QDir::cleanPath(databasePath), {engineProvider, engine, mock});
}

void unregisterTrial(const QString &databasePath)
{
    QMutexLocker locker(&registryMutex());
    registry().remove(QDir::cleanPath(databasePath));
}
}

EngineRoute engineRoute(const QVariantMap &engine)
{
    const QString provider = engine.value(QStringLiteral("provider")).toString();
    if (provider == QStringLiteral("mock")) {
        // The scripted models speak the Responses API, as OpenAI does.
        return {QStringLiteral("openai"), QStringLiteral("mock"), false};
    }
    if (provider == QStringLiteral("local")) {
        return {QStringLiteral("local"), QStringLiteral("forward/local"), true};
    }
    return {provider, QStringLiteral("forward/") + provider, false};
}

QVariantMap agentInput(const QVariantMap &config)
{
    const QVariantMap agent = config.value(QStringLiteral("agent")).toMap();
    const QVariantMap engine = config.value(QStringLiteral("engine")).toMap();
    const EngineRoute route = engineRoute(engine);
    QVariantMap generation{{QStringLiteral("provider"), route.agentProvider}, {QStringLiteral("model"), engine.value(QStringLiteral("model"))}};
    for (const QString &key : {QStringLiteral("temperature"), QStringLiteral("maxOutputTokens"), QStringLiteral("topP"), QStringLiteral("toolProfile")}) {
        if (engine.contains(key) && !engine.value(key).isNull()) {
            generation.insert(key, engine.value(key));
        }
    }
    QStringList permissions = config.value(QStringLiteral("tools")).toMap().value(QStringLiteral("permissions")).toStringList();
    // The runtime asks every Agent on a billing provider for models.paid.
    // Here the provider is the run's gateway, which holds the real limit.
    if (AIProvider::isPaid(route.agentProvider) && !permissions.contains(AgentPolicy::modelsPaid)) {
        permissions.append(AgentPolicy::modelsPaid);
    }
    QVariantMap input{
        {QStringLiteral("name"), agent.value(QStringLiteral("name")).toString().isEmpty() ? QStringLiteral("Lab subject") : agent.value(QStringLiteral("name"))},
        {QStringLiteral("generation"), generation},
        {QStringLiteral("context"), config.value(QStringLiteral("context"))},
        {QStringLiteral("policy"), QVariantMap{{QStringLiteral("permissions"), permissions}}},
    };
    // Skills: as the variant sets them, or the Agent default (auto).
    if (const QVariant skills = config.value(QStringLiteral("tools")).toMap().value(QStringLiteral("skills")); skills.isValid()) {
        input.insert(QStringLiteral("skills"), skills);
    }
    for (const QString &key : {QStringLiteral("role"), QStringLiteral("personality"), QStringLiteral("instructions")}) {
        if (!agent.value(key).toString().trimmed().isEmpty()) {
            input.insert(key, agent.value(key));
        }
    }
    return input;
}

QVariantMap receivedFromRequests(const QList<QJsonObject> &bodies, const QHash<QString, QString> &libraryIdsByArchivistId)
{
    QVariantList sources;
    QSet<QByteArray> seen;
    QStringList texts;
    QStringList paths;
    QSet<QString> datasetIds;
    for (const QString &id : libraryIdsByArchivistId) {
        datasetIds.insert(id);
    }
    const auto add = [&](const QString &path, const QString &library, const QString &kind, const QString &text, const QString &via) {
        const QByteArray key = QCryptographicHash::hash((via + QLatin1Char('|') + path + QLatin1Char('|') + text).toUtf8(), QCryptographicHash::Sha1);
        if (seen.contains(key)) {
            return;
        }
        seen.insert(key);
        const QString datasetLibrary = datasetIds.contains(library) ? library : libraryIdsByArchivistId.value(library, library);
        sources.append(QVariantMap{{QStringLiteral("path"), path},
                                   {QStringLiteral("library"), datasetLibrary},
                                   {QStringLiteral("kind"), kind.isEmpty() ? QStringLiteral("library") : kind},
                                   {QStringLiteral("tokens"), Mock::estimateTokens(text)},
                                   {QStringLiteral("text"), text.left(4000)},
                                   {QStringLiteral("via"), via}});
        if (!path.isEmpty() && !paths.contains(path)) {
            paths.append(path);
        }
    };
    const auto addBlocks = [&](const QString &text) {
        for (const Mock::SourceBlock &block : Mock::sourceBlocks(text)) {
            if (block.path.isEmpty() && block.kind != QStringLiteral("library")) {
                continue; // conversation recall, notes: text only
            }
            add(block.path, block.library, block.kind, block.text, QStringLiteral("context"));
        }
    };

    for (const QJsonObject &body : bodies) {
        const QString instructions = body.value(QStringLiteral("instructions")).toString();
        if (!instructions.isEmpty()) {
            texts.append(instructions);
            addBlocks(instructions);
        }
        const QJsonArray items = body.contains(QStringLiteral("messages")) ? body.value(QStringLiteral("messages")).toArray() : body.value(QStringLiteral("input")).toArray();
        for (const QJsonValue &value : items) {
            const QJsonObject item = value.toObject();
            const QString type = item.value(QStringLiteral("type")).toString();
            if (type == QStringLiteral("function_call_output") || item.value(QStringLiteral("role")).toString() == QStringLiteral("tool")) {
                const QString raw = type == QStringLiteral("function_call_output") ? item.value(QStringLiteral("output")).toString() : contentText(item.value(QStringLiteral("content")));
                texts.append(raw);
                const QJsonObject output = QJsonDocument::fromJson(raw.toUtf8()).object();
                const QJsonObject result = output.value(QStringLiteral("result")).isObject() ? output.value(QStringLiteral("result")).toObject() : output;
                for (const QJsonValue &match : result.value(QStringLiteral("matches")).toArray()) {
                    const QJsonObject m = match.toObject();
                    const QString text = m.value(QStringLiteral("text")).toString().isEmpty() ? m.value(QStringLiteral("excerpt")).toString() : m.value(QStringLiteral("text")).toString();
                    const QString path = m.value(QStringLiteral("relativePath")).toString().isEmpty() ? m.value(QStringLiteral("path")).toString() : m.value(QStringLiteral("relativePath")).toString();
                    add(path, m.value(QStringLiteral("libraryId")).toString(), QStringLiteral("library"), text, QStringLiteral("tool"));
                }
                const QJsonObject file = result.value(QStringLiteral("file")).toObject();
                if (!file.isEmpty()) {
                    add(file.value(QStringLiteral("relativePath")).toString(), file.value(QStringLiteral("libraryId")).toString(), QStringLiteral("library"),
                        result.value(QStringLiteral("content")).toString(), QStringLiteral("tool"));
                }
                continue;
            }
            if (type == QStringLiteral("function_call")) {
                texts.append(item.value(QStringLiteral("arguments")).toString());
                continue;
            }
            const QString content = contentText(item.value(QStringLiteral("content")));
            texts.append(content);
            if (content.contains(QStringLiteral("<source"))) {
                addBlocks(content);
            }
        }
    }
    return {{QStringLiteral("sources"), sources}, {QStringLiteral("paths"), paths}, {QStringLiteral("text"), texts.join(QStringLiteral("\n\n"))}};
}

TrialRunner::TrialRunner(Gateway *gateway, const Fixtures::Snapshot &snapshot, const Dataset &dataset, TrialSpec spec, QObject *parent)
    : QObject(parent), m_gateway(gateway), m_snapshot(snapshot), m_dataset(dataset), m_spec(std::move(spec))
{
    m_token = m_spec.trialId;
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this]() { cancel(QStringLiteral("The trial took longer than %1 s.").arg(m_spec.timeoutMs / 1000)); });
}

TrialRunner::~TrialRunner()
{
    if (m_runtime) {
        m_runtime->stop();
        delete m_runtime;
    }
    if (!m_profile.databasePath.isEmpty()) {
        Connections::unregisterTrial(m_profile.databasePath);
    }
}

void TrialRunner::start()
{
    m_clock.start();
    const QVariantMap config = m_spec.variant.value(QStringLiteral("config")).toMap();
    QString error;
    const auto profile = Fixtures::prepareTrial(m_snapshot, m_dataset, m_spec.directory, m_spec.testCase, agentInput(config),
                                                config.value(QStringLiteral("hat")).toString(), &error);
    if (!profile) {
        finish(QStringLiteral("failed"), QStringLiteral("Couldn't prepare the trial: %1").arg(error));
        return;
    }
    m_profile = *profile;
    const EngineRoute route = engineRoute(config.value(QStringLiteral("engine")).toMap());
    AIProvider::OpenAIConfig engine = m_gateway->connectionFor(m_token, route.route);
    engine.chatCompletions = route.chatCompletions;
    Connections::registerTrial(m_profile.databasePath, route.agentProvider, engine, m_gateway->connectionFor(m_token, QStringLiteral("mock")));

    m_runtime = new AIRuntime(this);
    connect(m_runtime, &AIRuntime::runEvent, this, &TrialRunner::onEvent);
    if (!m_runtime->start(m_profile.databasePath)) {
        finish(QStringLiteral("failed"), QStringLiteral("The AI runtime couldn't open the trial profile."));
        return;
    }
    m_setupMs = m_clock.elapsed();
    m_startedAt = m_clock.elapsed();
    m_timeout.start(m_spec.timeoutMs);
    m_runtime->startChatRun(m_profile.chatId, m_spec.testCase.value(QStringLiteral("question")).toString(), this, [this](const CoreResult &result) {
        if (!result.ok) {
            finish(QStringLiteral("failed"), result.errorMessage);
            return;
        }
        m_runId = result.value.toMap().value(QStringLiteral("run")).toMap().value(QStringLiteral("id")).toString();
        if (!m_cancelReason.isEmpty()) {
            m_runtime->cancelRun(m_runId, this);
        }
    });
}

void TrialRunner::cancel(const QString &reason)
{
    if (m_done) {
        return;
    }
    m_cancelReason = reason;
    if (m_runtime && !m_runId.isEmpty()) {
        m_runtime->cancelRun(m_runId, this);
        // A run that never answers the cancel still ends.
        QTimer::singleShot(5000, this, [this]() { finish(QStringLiteral("cancelled"), m_cancelReason); });
    } else if (!m_runtime) {
        finish(QStringLiteral("cancelled"), reason);
    }
}

void TrialRunner::onEvent(const QVariantMap &event)
{
    const QString type = event.value(QStringLiteral("eventType")).toString();
    const QVariantMap payload = event.value(QStringLiteral("payload")).toMap();
    const qint64 now = m_clock.elapsed();
    if (type != QStringLiteral("model.delta")) {
        m_events.append(QVariantMap{{QStringLiteral("type"), type}, {QStringLiteral("atMs"), now - m_startedAt}});
    }
    if (type == QStringLiteral("model.delta") && m_firstDeltaAt < 0) {
        m_firstDeltaAt = now;
        m_events.append(QVariantMap{{QStringLiteral("type"), QStringLiteral("model.firstDelta")}, {QStringLiteral("atMs"), now - m_startedAt}});
    } else if (type == QStringLiteral("context.started")) {
        m_contextStartedAt = now;
    } else if (type == QStringLiteral("context.completed") && m_contextStartedAt >= 0) {
        m_contextMs += now - m_contextStartedAt;
        m_contextStartedAt = -1;
    } else if (type == QStringLiteral("retrieval.started")) {
        m_retrievalStartedAt = now;
    } else if (type == QStringLiteral("retrieval.completed") && m_retrievalStartedAt >= 0) {
        m_retrievalMs += now - m_retrievalStartedAt;
        m_retrievalStartedAt = -1;
    }
    if (payload.contains(QStringLiteral("usage"))) {
        m_usage = payload.value(QStringLiteral("usage")).toMap();
    }
    if (type == QStringLiteral("run.completed")) {
        finish(QStringLiteral("completed"), {});
    } else if (type == QStringLiteral("run.failed")) {
        finish(QStringLiteral("failed"), payload.value(QStringLiteral("message")).toString());
    } else if (type == QStringLiteral("run.cancelled")) {
        finish(QStringLiteral("cancelled"), m_cancelReason.isEmpty() ? QStringLiteral("Cancelled.") : m_cancelReason);
    }
}

void TrialRunner::finish(const QString &status, const QString &error)
{
    if (m_done) {
        return;
    }
    m_done = true;
    m_timeout.stop();
    m_endedAt = m_clock.elapsed();
    if (m_runtime) {
        disconnect(m_runtime, nullptr, this, nullptr);
        m_runtime->stop();
    }
    // The runtime can finish its turn a moment before the gateway records
    // the request it answered; wait (briefly) for every record.
    waitForRecords(status, error, 0);
}

void TrialRunner::waitForRecords(const QString &status, const QString &error, int waitedMs)
{
    if (m_gateway && m_gateway->openRequests(m_token) > 0 && waitedMs < 3000) {
        QTimer::singleShot(10, this, [this, status, error, waitedMs]() { waitForRecords(status, error, waitedMs + 10); });
        return;
    }
    QVariantMap trial = collect(status, error);
    delete m_runtime;
    m_runtime = nullptr;
    if (!m_profile.databasePath.isEmpty()) {
        Connections::unregisterTrial(m_profile.databasePath);
    }
    if (!m_spec.keepProfile) {
        Fixtures::removeTrial(m_profile);
    }
    emit finished(trial);
}

QVariantMap TrialRunner::collect(const QString &status, const QString &error)
{
    const QVariantMap config = m_spec.variant.value(QStringLiteral("config")).toMap();
    QVariantMap trial{
        {QStringLiteral("trialId"), m_spec.trialId},
        {QStringLiteral("index"), m_spec.index},
        {QStringLiteral("variantId"), m_spec.variant.value(QStringLiteral("id"))},
        {QStringLiteral("variantHash"), m_spec.variant.value(QStringLiteral("hash"))},
        {QStringLiteral("caseId"), m_spec.testCase.value(QStringLiteral("id"))},
        {QStringLiteral("split"), m_spec.testCase.value(QStringLiteral("split"))},
        {QStringLiteral("domain"), m_spec.testCase.value(QStringLiteral("domain"))},
        {QStringLiteral("repetition"), m_spec.repetition},
        {QStringLiteral("seed"), QString::number(m_spec.seed)},
        {QStringLiteral("status"), status},
        {QStringLiteral("question"), m_spec.testCase.value(QStringLiteral("question"))},
        {QStringLiteral("agentPersonality"), config.value(QStringLiteral("agent")).toMap().value(QStringLiteral("personality"))},
        {QStringLiteral("seededMessages"), m_profile.seededMessages},
    };
    if (!error.isEmpty()) {
        trial.insert(QStringLiteral("error"), error);
    }

    // What the runtime stored.
    if (!m_profile.databasePath.isEmpty()) {
        try {
            CoreDatabase database;
            database.open(m_profile.databasePath);
            const QVariantList messages = ChatRepository::messages(database, m_profile.chatId);
            if (!messages.isEmpty()) {
                const QVariantMap last = messages.last().toMap();
                if (last.value(QStringLiteral("role")).toString() == QStringLiteral("assistant")) {
                    trial.insert(QStringLiteral("answer"), last.value(QStringLiteral("content")));
                    try {
                        const QVariantMap context = ChatRepository::contextRun(database, m_profile.chatId, last.value(QStringLiteral("id")).toString());
                        trial.insert(QStringLiteral("manifest"), context.value(QStringLiteral("manifest")));
                        trial.insert(QStringLiteral("warnings"), context.value(QStringLiteral("warnings")));
                        trial.insert(QStringLiteral("compiler"), context.value(QStringLiteral("compiler")));
                        trial.insert(QStringLiteral("contextSources"), context.value(QStringLiteral("sources")));
                    } catch (const CoreError &) {
                        // No context stored (the run failed before compiling).
                    }
                }
            }
            if (!m_profile.hatId.isEmpty()) {
                if (const auto hat = UserHats::hatById(database, m_profile.hatId)) {
                    trial.insert(QStringLiteral("hat"), QVariantMap{{QStringLiteral("id"), m_spec.testCase.value(QStringLiteral("hat"))},
                                                                    {QStringLiteral("name"), hat->value(QStringLiteral("name"))},
                                                                    {QStringLiteral("communication"), hat->value(QStringLiteral("communication"))}});
                }
            }
            QVariantList calls;
            if (!m_runId.isEmpty()) {
                for (const QVariantMap &row : database.prepare(QStringLiteral(
                                                  "SELECT tool_id AS tool, status, error_code AS code, error_message AS error, duration_ms AS durationMs FROM ai_tool_executions WHERE run_id = ? ORDER BY rowid"))
                                                  .bind(1, m_runId)
                                                  .all()) {
                    calls.append(row);
                }
            }
            trial.insert(QStringLiteral("toolCalls"), calls);
            database.close();
        } catch (const CoreError &failure) {
            trial.insert(QStringLiteral("collectError"), failure.message());
        }
    }

    // What the gateway saw.
    QList<QJsonObject> bodies;
    QVariantList requests;
    int refused = 0;
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    qint64 cachedTokens = 0;
    int modelRequests = 0;
    int unreportedRequests = 0;
    qint64 firstByteMs = -1;
    const QList<RecordedRequest> records = m_gateway ? m_gateway->takeRecords(m_token) : QList<RecordedRequest>{};
    for (const RecordedRequest &record : records) {
        const bool model = record.endpoint == QStringLiteral("responses") || record.endpoint == QStringLiteral("chat/completions");
        if (model && !record.refused) {
            bodies.append(record.body);
            ++modelRequests;
            inputTokens += record.inputTokens;
            outputTokens += record.outputTokens;
            cachedTokens += record.cachedTokens;
            unreportedRequests += record.usageReported ? 0 : 1;
            if (firstByteMs < 0 && record.firstByteMs >= 0) {
                firstByteMs = record.firstByteMs;
            }
        }
        refused += record.refused ? 1 : 0;
        QString body = trimmedBody(record.body);
        const bool truncated = body.size() > maximumStoredBodyCharacters;
        requests.append(QVariantMap{
            {QStringLiteral("route"), record.route},
            {QStringLiteral("endpoint"), record.endpoint},
            {QStringLiteral("status"), record.status},
            {QStringLiteral("refused"), record.refused},
            {QStringLiteral("refusal"), record.refusal},
            {QStringLiteral("firstByteMs"), record.firstByteMs},
            {QStringLiteral("durationMs"), record.durationMs},
            {QStringLiteral("inputTokens"), record.inputTokens},
            {QStringLiteral("outputTokens"), record.outputTokens},
            {QStringLiteral("cachedTokens"), record.cachedTokens},
            {QStringLiteral("usageReported"), record.usageReported},
            {QStringLiteral("servedModel"), record.servedModel.isEmpty() ? QVariant() : QVariant(record.servedModel)},
            {QStringLiteral("systemFingerprint"), record.systemFingerprint.isEmpty() ? QVariant() : QVariant(record.systemFingerprint)},
            {QStringLiteral("instructionsSha256"), instructionsHash(record.body)},
            {QStringLiteral("reply"), record.text.left(20000)},
            {QStringLiteral("body"), truncated ? QVariant(body.left(maximumStoredBodyCharacters)) : QVariant(record.body.toVariantMap())},
            {QStringLiteral("bodyTruncated"), truncated},
        });
    }
    trial.insert(QStringLiteral("requests"), requests);
    trial.insert(QStringLiteral("received"), receivedFromRequests(bodies, m_snapshot.datasetLibrary));

    const EngineRoute route = engineRoute(config.value(QStringLiteral("engine")).toMap());
    const QString model = config.value(QStringLiteral("engine")).toMap().value(QStringLiteral("model")).toString();
    qint64 cost = 0;
    QString basis;
    if (route.route == QStringLiteral("mock")) {
        cost = (inputTokens * referenceInputMicrosPerMillion + outputTokens * referenceOutputMicrosPerMillion) / 1'000'000;
        basis = QStringLiteral("estimated at the lab's reference price ($0.40 in, $1.60 out per million tokens); scripted models cost nothing");
    } else if (route.agentProvider == QStringLiteral("local")) {
        basis = QStringLiteral("local server: free");
    } else if (const auto price = ModelPrices::find(route.agentProvider, model)) {
        cost = (inputTokens * price->input + outputTokens * price->output) / 1'000'000;
        basis = QStringLiteral("list prices checked %1").arg(ModelPrices::checkedOn);
    } else {
        basis = QStringLiteral("no list price known");
    }
    // A request whose provider reported no usage makes the trial's token
    // counts (and a cost computed from them) unknown, never zero: they are
    // left null, and the metrics built from them are missing, not 0.
    const bool tokensKnown = unreportedRequests == 0;
    QVariantMap usage = m_usage;
    usage.insert(QStringLiteral("gatewayRequests"), modelRequests);
    usage.insert(QStringLiteral("unreportedRequests"), unreportedRequests);
    usage.insert(QStringLiteral("tokens"), tokensKnown ? QStringLiteral("measured") : QStringLiteral("unknown"));
    usage.insert(QStringLiteral("gatewayInputTokens"), tokensKnown ? QVariant(inputTokens) : QVariant());
    usage.insert(QStringLiteral("gatewayOutputTokens"), tokensKnown ? QVariant(outputTokens) : QVariant());
    usage.insert(QStringLiteral("gatewayCachedTokens"), tokensKnown ? QVariant(cachedTokens) : QVariant());
    usage.insert(QStringLiteral("refusedRequests"), refused);
    const bool costKnown = tokensKnown || route.agentProvider == QStringLiteral("local");
    usage.insert(QStringLiteral("costMicros"), costKnown ? QVariant(cost) : QVariant());
    usage.insert(QStringLiteral("costBasis"), costKnown ? basis : QStringLiteral("unknown: a provider reported no usage"));
    if (!tokensKnown) {
        usage.insert(QStringLiteral("inputTokens"), QVariant());
        usage.insert(QStringLiteral("outputTokens"), QVariant());
        usage.insert(QStringLiteral("cachedTokens"), QVariant());
    } else if (!usage.contains(QStringLiteral("inputTokens"))) {
        usage.insert(QStringLiteral("inputTokens"), inputTokens);
        usage.insert(QStringLiteral("outputTokens"), outputTokens);
    }
    trial.insert(QStringLiteral("usage"), usage);

    QVariantMap timing{
        {QStringLiteral("setupMs"), m_setupMs},
        {QStringLiteral("compileMs"), m_contextMs},
        {QStringLiteral("retrievalMs"), m_retrievalMs},
        {QStringLiteral("latencyMs"), m_startedAt >= 0 && m_endedAt >= 0 ? QVariant(m_endedAt - m_startedAt) : QVariant()},
        {QStringLiteral("ttftMs"), m_firstDeltaAt >= 0 ? QVariant(m_firstDeltaAt - m_startedAt) : QVariant()},
        {QStringLiteral("providerFirstByteMs"), firstByteMs >= 0 ? QVariant(firstByteMs) : QVariant()},
    };
    trial.insert(QStringLiteral("timing"), timing);
    trial.insert(QStringLiteral("events"), m_events);
    trial.insert(QStringLiteral("runId"), m_runId);
    return trial;
}
}
