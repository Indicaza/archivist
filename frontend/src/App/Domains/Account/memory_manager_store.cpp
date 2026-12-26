#include "memory_manager_store.h"

#include "memory_presentation.h"

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/AI/context_compilers.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Knowledge/librarian_store.h"
#include "Core/Domains/Knowledge/librarian_types.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Memory/memory_formation.h"
#include "Core/Domains/Memory/memory_model_formation.h"
#include "Core/Domains/Memory/memory_store.h"
#include "Core/Domains/Retrieval/embedding_config.h"
#include "Core/Domains/Retrieval/embedding_index.h"
#include "Core/Domains/UserIntelligence/user_hats.h"
#include "Core/core_error.h"
#include "Core/core_runtime.h"

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <algorithm>

namespace
{
const QString unavailable = QStringLiteral("Archivist's database isn't ready.");
namespace MF = Memory::ModelFormation;

// Built on first use: a namespace-scope list built from the inline
// Librarian::FindingKind strings can be initialised before them (MSVC
// does), leaving four empty strings, so no memory finding matched.
const QStringList &memoryFindingKinds()
{
    static const QStringList kinds{
        Librarian::FindingKind::duplicateMemory,
        Librarian::FindingKind::staleMemory,
        Librarian::FindingKind::memoryConflict,
        Librarian::FindingKind::relationshipSuggestion,
    };
    return kinds;
}

QString statusFor(const QString &view)
{
    if (view == QStringLiteral("replaced")) {
        return QStringLiteral("superseded");
    }
    if (view == QStringLiteral("archived")) {
        return QStringLiteral("archived");
    }
    return QStringLiteral("active");
}

QString sinceFor(const QString &period)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    QDateTime since;
    if (period == QStringLiteral("week")) {
        since = now.addDays(-7);
    } else if (period == QStringLiteral("month")) {
        since = now.addDays(-30);
    } else if (period == QStringLiteral("year")) {
        since = now.addDays(-365);
    }
    return since.isValid() ? since.toString(Qt::ISODateWithMs) : QString();
}

QStringList memoryIdsOf(const QVariantList &evidence)
{
    QStringList ids;
    for (const QVariant &value : evidence) {
        const QString id = value.toMap().value(QStringLiteral("memoryId")).toString();
        if (!id.isEmpty() && !ids.contains(id)) {
            ids.append(id);
        }
    }
    return ids;
}

QString groupKey(QStringList ids)
{
    ids.sort();
    return ids.join(QLatin1Char(','));
}

// The method the person sees, from the stored strategy.
QString methodFor(const QString &strategy)
{
    if (strategy == MF::Strategy::local || strategy == MF::Strategy::cloud) {
        return QStringLiteral("every");
    }
    return strategy == MF::Strategy::adaptive ? strategy : QStringLiteral("static");
}
}

MemoryManagerStore::MemoryManagerStore(QObject *parent)
    : QObject(parent)
{
}

QVariantMap MemoryManagerStore::coreFilter() const
{
    QVariantMap filter;
    for (const char *key : {"agentId", "hatId", "libraryId", "kind", "origin", "query"}) {
        const QString value = m_filter.value(QLatin1String(key)).toString();
        if (!value.isEmpty()) {
            filter.insert(QLatin1String(key), value);
        }
    }
    const QString since = sinceFor(m_filter.value(QStringLiteral("period")).toString());
    if (!since.isEmpty()) {
        filter.insert(QStringLiteral("since"), since);
    }
    return filter;
}

void MemoryManagerStore::setFilter(const QString &key, const QString &value)
{
    static const QSet<QString> keys{QStringLiteral("view"), QStringLiteral("agentId"), QStringLiteral("hatId"), QStringLiteral("libraryId"),
                                    QStringLiteral("kind"), QStringLiteral("origin"), QStringLiteral("period"), QStringLiteral("query")};
    if (!keys.contains(key) || m_filter.value(key).toString() == value) {
        return;
    }
    m_filter.insert(key, value);
    reload();
}

void MemoryManagerStore::clearFilters()
{
    m_filter = {{QStringLiteral("view"), m_filter.value(QStringLiteral("view"), QStringLiteral("current"))}};
    reload();
}

void MemoryManagerStore::reload()
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return;
    }
    try {
        CoreDatabase &database = core->reader();
        const QVariantMap filter = coreFilter();

        // Names for everything a memory can belong to.
        QHash<QString, QString> agentNames;
        QVariantList agents;
        for (const QVariant &value : AgentRepository::activeAgents(database)) {
            const QVariantMap agent = value.toMap();
            const QString id = agent.value(QStringLiteral("id")).toString();
            agentNames.insert(id, agent.value(QStringLiteral("name")).toString());
            // "on"; "off" (turned off in its config); "unsupported" (its
            // context method has no memories: only Context Assembly does).
            const QVariantMap context = agent.value(QStringLiteral("context")).toMap();
            const QVariantMap compiler = context.value(QStringLiteral("compiler")).toMap();
            const bool assembly = compiler.value(QStringLiteral("id")).toString() == QStringLiteral("context-assembly")
                && compiler.value(QStringLiteral("version")).toInt() == 3;
            const bool reads = ContextCompilers::readsMemories(context);
            agents.append(QVariantMap{{QStringLiteral("id"), id},
                                      {QStringLiteral("name"), agent.value(QStringLiteral("name"))},
                                      {QStringLiteral("readsMemories"), reads},
                                      {QStringLiteral("memoryUse"), reads ? QStringLiteral("on") : assembly ? QStringLiteral("off") : QStringLiteral("unsupported")}});
        }
        QHash<QString, QString> hatNames;
        for (const QVariant &value : UserHats::hats(database)) {
            hatNames.insert(value.toMap().value(QStringLiteral("id")).toString(), value.toMap().value(QStringLiteral("name")).toString());
        }
        QHash<QString, QString> libraryNames;
        const QVariantList libraryRows = LibraryRepository::activeLibraries(database);
        for (const QVariant &value : libraryRows) {
            libraryNames.insert(value.toMap().value(QStringLiteral("id")).toString(), value.toMap().value(QStringLiteral("name")).toString());
        }

        QVariantMap facets = Memory::facets(database);
        const auto named = [](QVariantList list, const QHash<QString, QString> &names, const QString &fallback) {
            for (QVariant &value : list) {
                QVariantMap item = value.toMap();
                const QString name = names.value(item.value(QStringLiteral("id")).toString());
                item.insert(QStringLiteral("name"), name.isEmpty() ? fallback : name);
                value = item;
            }
            return list;
        };
        facets.insert(QStringLiteral("agents"), named(facets.value(QStringLiteral("agents")).toList(), agentNames, QStringLiteral("Removed Agent")));
        facets.insert(QStringLiteral("hats"), named(facets.value(QStringLiteral("hats")).toList(), hatNames, QStringLiteral("Removed Hat")));
        facets.insert(QStringLiteral("libraries"), named(facets.value(QStringLiteral("libraries")).toList(), libraryNames, QStringLiteral("Removed Library")));
        m_facets = facets;

        // Needs attention: open librarian findings about memories, and
        // near-duplicates found now that no finding covers yet.
        QVariantList attention;
        QSet<QString> coveredGroups;
        for (const QVariant &libraryValue : libraryRows) {
            const QString libraryId = libraryValue.toMap().value(QStringLiteral("id")).toString();
            if (!filter.value(QStringLiteral("libraryId")).toString().isEmpty() && filter.value(QStringLiteral("libraryId")).toString() != libraryId) {
                continue;
            }
            for (const QVariant &value : LibrarianStore::findings(database, libraryId, QStringLiteral("all"), 200)) {
                const QVariantMap finding = value.toMap();
                const QString kind = finding.value(QStringLiteral("kind")).toString();
                if (!memoryFindingKinds().contains(kind)) {
                    continue;
                }
                const QStringList ids = memoryIdsOf(finding.value(QStringLiteral("evidence")).toList());
                const QString status = finding.value(QStringLiteral("status")).toString();
                if (kind == Librarian::FindingKind::duplicateMemory) {
                    coveredGroups.insert(groupKey(ids));
                }
                if (status != Librarian::FindingStatus::open && status != Librarian::FindingStatus::proposed) {
                    continue;
                }
                // Only what still holds: a memory since forgotten or set
                // aside needs nothing.
                QVariantList memories;
                for (const QString &id : ids) {
                    try {
                        const QVariantMap memory = Memory::memory(database, id);
                        if (memory.value(QStringLiteral("status")).toString() == QStringLiteral("active")) {
                            memories.append(memory);
                        }
                    } catch (const std::exception &) {
                    }
                }
                if (memories.isEmpty() || (kind == Librarian::FindingKind::duplicateMemory && memories.size() < 2)) {
                    continue;
                }
                attention.append(QVariantMap{
                    {QStringLiteral("id"), finding.value(QStringLiteral("id"))},
                    {QStringLiteral("type"), kind},
                    {QStringLiteral("findingId"), finding.value(QStringLiteral("id"))},
                    {QStringLiteral("libraryId"), libraryId},
                    {QStringLiteral("libraryName"), libraryNames.value(libraryId)},
                    {QStringLiteral("title"), finding.value(QStringLiteral("title"))},
                    {QStringLiteral("detail"), finding.value(QStringLiteral("detail"))},
                    {QStringLiteral("pageTitle"), finding.value(QStringLiteral("pageTitle"))},
                    {QStringLiteral("createdAt"), finding.value(QStringLiteral("createdAt"))},
                    {QStringLiteral("memories"), MemoryPresentation::described(database, memories)},
                });
            }
            // This reload runs on the UI thread: the view compares the newest
            // 2,000 memories of each Library (tens of milliseconds); the
            // maintenance librarian compares every memory in the background
            // and its findings are listed above.
            for (const Memory::DuplicateGroup &group : Memory::duplicates(database, libraryId, 0.8, 2000)) {
                if (coveredGroups.contains(groupKey(group.memoryIds))) {
                    continue;
                }
                QVariantList memories;
                for (const QString &id : group.memoryIds) {
                    memories.append(Memory::memory(database, id));
                }
                attention.append(QVariantMap{
                    {QStringLiteral("id"), QStringLiteral("duplicates:") + libraryId + QLatin1Char(':') + groupKey(group.memoryIds)},
                    {QStringLiteral("type"), Librarian::FindingKind::duplicateMemory},
                    {QStringLiteral("findingId"), QString()},
                    {QStringLiteral("libraryId"), libraryId},
                    {QStringLiteral("libraryName"), libraryNames.value(libraryId)},
                    {QStringLiteral("title"), QStringLiteral("Remembered %1 times").arg(group.memoryIds.size())},
                    {QStringLiteral("detail"), QStringLiteral("These say nearly the same thing.")},
                    {QStringLiteral("createdAt"), QString()},
                    {QStringLiteral("memories"), MemoryPresentation::described(database, memories)},
                });
            }
        }
        m_attention = attention;

        const QString view = m_filter.value(QStringLiteral("view"), QStringLiteral("current")).toString();
        if (view == QStringLiteral("attention")) {
            m_memories.clear();
        } else {
            QVariantMap listFilter = filter;
            listFilter.insert(QStringLiteral("status"), statusFor(view));
            m_memories = MemoryPresentation::described(database, Memory::list(database, listFilter));
        }
        const QVariantMap counts = Memory::counts(database, filter);
        m_counts = {
            {QStringLiteral("current"), counts.value(QStringLiteral("active")).toInt()},
            {QStringLiteral("replaced"), counts.value(QStringLiteral("superseded")).toInt()},
            {QStringLiteral("archived"), counts.value(QStringLiteral("archived")).toInt()},
            {QStringLiteral("attention"), attention.size()},
        };

        // Controls: forming (global), using (per Agent), sending (per Library).
        const MF::Settings settings = MF::settings(database);
        const MF::Usage usage = MF::usage(database);
        const bool cloudConsented = settings.cloudConsentProvider == AIProvider::openAIProvider && !settings.cloudConsentedAt.isEmpty();
        const bool reportedTokens = usage.requests > usage.unreportedRequests || usage.requests == 0;
        QVariantList libraries;
        const Retrieval::EmbeddingConfig embedding = Retrieval::currentEmbeddingConfig();
        for (const QVariant &value : libraryRows) {
            const QString id = value.toMap().value(QStringLiteral("id")).toString();
            QVariantMap row = EmbeddingIndex::memoryCounts(database, id, embedding);
            row.insert(QStringLiteral("id"), id);
            row.insert(QStringLiteral("name"), libraryNames.value(id));
            libraries.append(row);
        }
        m_controls = {
            {QStringLiteral("formation"), QVariantMap{
                {QStringLiteral("enabled"), Memory::formationEnabled(database)},
                {QStringLiteral("strategy"), settings.strategy},
                {QStringLiteral("method"), methodFor(settings.strategy)},
                {QStringLiteral("where"), settings.strategy == MF::Strategy::cloud || (settings.strategy == MF::Strategy::adaptive && settings.localModel.isEmpty() && cloudConsented)
                                              ? QStringLiteral("openai")
                                              : QStringLiteral("device")},
                {QStringLiteral("localModel"), settings.localModel},
                {QStringLiteral("cloudModel"), settings.cloudModel},
                {QStringLiteral("cloudConsented"), cloudConsented},
                {QStringLiteral("dailyRequestLimit"), settings.dailyRequestLimit},
                {QStringLiteral("usage"), QVariantMap{
                    {QStringLiteral("day"), usage.day},
                    {QStringLiteral("requests"), usage.requests},
                    // Unknown stays unknown: never shown as zero.
                    {QStringLiteral("inputTokens"), reportedTokens ? QVariant(usage.inputTokens) : QVariant()},
                    {QStringLiteral("outputTokens"), reportedTokens ? QVariant(usage.outputTokens) : QVariant()},
                    {QStringLiteral("unreportedRequests"), usage.unreportedRequests},
                }},
            }},
            {QStringLiteral("pauses"), Memory::pauses(database)},
            {QStringLiteral("agents"), agents},
            {QStringLiteral("libraries"), libraries},
        };
    } catch (const std::exception &error) {
        setError(QString::fromUtf8(error.what()));
    }
    emit changed();
}

QVariantList MemoryManagerStore::history(const QString &id) const
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return {};
    }
    try {
        return MemoryPresentation::described(core->reader(), Memory::history(core->reader(), id));
    } catch (const std::exception &) {
        return {};
    }
}

QVariantMap MemoryManagerStore::attentionItem(const QString &id) const
{
    for (const QVariant &value : m_attention) {
        if (value.toMap().value(QStringLiteral("id")).toString() == id) {
            return value.toMap();
        }
    }
    return {};
}

void MemoryManagerStore::mutate(Job job, const char *operation)
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        setError(unavailable);
        return;
    }
    clearError();
    m_busy = true;
    emit busyChanged();
    core->write(std::move(job), this, [this](const CoreResult &result) {
        m_busy = false;
        emit busyChanged();
        if (!result.ok) {
            setError(result.errorMessage);
        }
        reload();
    }, operation);
}

void MemoryManagerStore::correct(const QString &id, const QString &content)
{
    mutate([id, content](CoreDatabase &database) { return QVariant(Memory::correct(database, id, content)); }, "memory-correct");
}

void MemoryManagerStore::archive(const QString &id)
{
    mutate([id](CoreDatabase &database) {
        Memory::archive(database, id);
        return QVariant();
    }, "memory-archive");
}

void MemoryManagerStore::restore(const QString &id)
{
    mutate([id](CoreDatabase &database) {
        Memory::restore(database, id);
        return QVariant();
    }, "memory-restore");
}

void MemoryManagerStore::forget(const QString &id)
{
    mutate([id](CoreDatabase &database) {
        Memory::forget(database, id);
        return QVariant();
    }, "memory-forget");
}

namespace
{
// Closes the item: its finding is dismissed; a duplicate group found now is
// recorded as a dismissed finding, so the same group is not asked again.
void close(CoreDatabase &database, const QVariantMap &item)
{
    QString findingId = item.value(QStringLiteral("findingId")).toString();
    if (findingId.isEmpty()) {
        LibrarianStore::FindingDraft draft;
        draft.libraryId = item.value(QStringLiteral("libraryId")).toString();
        draft.librarian = Librarian::Kind::maintenance;
        draft.kind = Librarian::FindingKind::duplicateMemory;
        draft.title = item.value(QStringLiteral("title")).toString();
        draft.detail = item.value(QStringLiteral("detail")).toString();
        QStringList ids;
        for (const QVariant &memory : item.value(QStringLiteral("memories")).toList()) {
            ids.append(memory.toMap().value(QStringLiteral("id")).toString());
            draft.evidence.append(QVariantMap{{QStringLiteral("memoryId"), ids.constLast()}});
        }
        ids.sort();
        draft.identity = ids;
        findingId = LibrarianStore::recordFinding(database, draft).findingId;
    }
    LibrarianStore::setFindingStatus(database, findingId, Librarian::FindingStatus::dismissed);
}
}

void MemoryManagerStore::keepOne(const QString &attentionId, const QString &keepId)
{
    const QVariantMap item = attentionItem(attentionId);
    if (item.isEmpty()) {
        return;
    }
    mutate([item, keepId](CoreDatabase &database) {
        // One write job is one transaction (CoreRuntime::write).
        for (const QVariant &memory : item.value(QStringLiteral("memories")).toList()) {
            const QString id = memory.toMap().value(QStringLiteral("id")).toString();
            if (id != keepId) {
                Memory::archive(database, id);
            }
        }
        close(database, item);
        return QVariant();
    }, "memory-keep-one");
}

void MemoryManagerStore::setAsideFinding(const QString &attentionId)
{
    const QVariantMap item = attentionItem(attentionId);
    if (item.isEmpty()) {
        return;
    }
    mutate([item](CoreDatabase &database) {
        for (const QVariant &memory : item.value(QStringLiteral("memories")).toList()) {
            Memory::archive(database, memory.toMap().value(QStringLiteral("id")).toString());
        }
        close(database, item);
        return QVariant();
    }, "memory-finding-set-aside");
}

void MemoryManagerStore::dismiss(const QString &attentionId)
{
    const QVariantMap item = attentionItem(attentionId);
    if (item.isEmpty()) {
        return;
    }
    mutate([item](CoreDatabase &database) {
        close(database, item);
        return QVariant();
    }, "memory-finding-dismiss");
}

void MemoryManagerStore::setFormationEnabled(bool enabled)
{
    mutate([enabled](CoreDatabase &database) {
        Memory::setFormationEnabled(database, enabled);
        return QVariant();
    }, "memory-formation-setting");
}

void MemoryManagerStore::setFormationMethod(const QString &method)
{
    mutate([method](CoreDatabase &database) {
        MF::Settings settings = MF::settings(database);
        const bool cloud = settings.strategy == MF::Strategy::cloud
            || (settings.strategy == MF::Strategy::adaptive && settings.localModel.isEmpty() && settings.cloudConsentProvider == AIProvider::openAIProvider);
        if (method == QStringLiteral("static")) {
            settings.strategy = MF::Strategy::staticRules;
        } else if (method == QStringLiteral("adaptive")) {
            settings.strategy = MF::Strategy::adaptive;
        } else if (method == QStringLiteral("every")) {
            settings.strategy = cloud ? MF::Strategy::cloud : MF::Strategy::local;
        } else {
            throw CoreError(QStringLiteral("Unknown way of remembering."));
        }
        MF::setSettings(database, settings);
        return QVariant();
    }, "memory-formation-method");
}

void MemoryManagerStore::setFormationModel(const QString &where, const QString &model, bool consent)
{
    mutate([where, model = model.trimmed(), consent](CoreDatabase &database) {
        MF::Settings settings = MF::settings(database);
        if (where == QStringLiteral("device")) {
            // On this computer: nothing leaves it, so cloud consent ends.
            settings.localModel = model;
            settings.cloudConsentProvider.clear();
            settings.cloudConsentedAt.clear();
            if (settings.strategy == MF::Strategy::cloud) {
                settings.strategy = MF::Strategy::local;
            }
        } else if (where == QStringLiteral("openai")) {
            if (!consent || model.isEmpty()) {
                throw CoreError(QStringLiteral("Sending messages to OpenAI needs a model and your consent."));
            }
            settings.cloudModel = model;
            settings.localModel.clear();
            settings.cloudConsentProvider = AIProvider::openAIProvider;
            settings.cloudConsentedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
            if (settings.strategy == MF::Strategy::local) {
                settings.strategy = MF::Strategy::cloud;
            }
        } else {
            throw CoreError(QStringLiteral("Unknown place to form memories."));
        }
        MF::setSettings(database, settings);
        return QVariant();
    }, "memory-formation-model");
}

void MemoryManagerStore::setDailyRequestLimit(int limit)
{
    mutate([limit](CoreDatabase &database) {
        MF::Settings settings = MF::settings(database);
        settings.dailyRequestLimit = std::clamp(limit, 0, 1000);
        MF::setSettings(database, settings);
        return QVariant();
    }, "memory-formation-limit");
}

void MemoryManagerStore::includePause(const QString &pauseId)
{
    mutate([pauseId](CoreDatabase &database) { return QVariant(Memory::includePause(database, pauseId)); }, "memory-include-pause");
}

void MemoryManagerStore::clearError()
{
    if (!m_errorMessage.isEmpty()) {
        m_errorMessage.clear();
        emit errorMessageChanged();
    }
}

void MemoryManagerStore::setError(const QString &message)
{
    m_errorMessage = message;
    emit errorMessageChanged();
}
