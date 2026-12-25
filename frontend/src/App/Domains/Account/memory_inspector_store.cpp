#include "memory_inspector_store.h"

#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Memory/memory_formation.h"
#include "Core/Domains/Memory/memory_store.h"
#include "Core/core_runtime.h"

#include <QHash>
#include <algorithm>

namespace
{
const QString unavailable = QStringLiteral("Archivist's database isn't ready.");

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

// Who a memory belongs to and where it came from, in words the list shows.
QVariantList described(CoreDatabase &database, const QVariantList &memories)
{
    QHash<QString, QString> agentNames;
    QHash<QString, QString> chatTitles;
    QVariantList result;
    for (const QVariant &value : memories) {
        QVariantMap memory = value.toMap();
        const QString agentId = memory.value(QStringLiteral("agentId")).toString();
        if (!agentId.isEmpty() && !agentNames.contains(agentId)) {
            const auto agent = AgentRepository::agentById(database, agentId);
            agentNames.insert(agentId, agent ? agent->value(QStringLiteral("name")).toString() : QString());
        }
        memory.insert(QStringLiteral("agentName"), agentNames.value(agentId));

        QString chatId;
        QString excerpt;
        int messages = 0;
        for (const QVariant &sourceValue : memory.value(QStringLiteral("sources")).toList()) {
            const QVariantMap source = sourceValue.toMap();
            if (source.value(QStringLiteral("type")).toString() != QStringLiteral("chat-message")) {
                continue;
            }
            ++messages;
            if (chatId.isEmpty()) {
                chatId = source.value(QStringLiteral("chatId")).toString();
            }
            if (excerpt.isEmpty()) {
                const auto row = database.prepare(QStringLiteral("SELECT content FROM messages WHERE id = ?"))
                                     .bind(1, source.value(QStringLiteral("messageId")))
                                     .one();
                if (row) {
                    excerpt = row->value(QStringLiteral("content")).toString().simplified().left(220);
                }
            }
        }
        if (chatId.isEmpty()) {
            chatId = memory.value(QStringLiteral("chatId")).toString();
        }
        if (!chatId.isEmpty() && !chatTitles.contains(chatId)) {
            const auto row = database.prepare(QStringLiteral("SELECT title FROM chats WHERE id = ?")).bind(1, chatId).one();
            chatTitles.insert(chatId, row ? row->value(QStringLiteral("title")).toString() : QString());
        }
        // What replaced it, in its own words.
        const QString replacedBy = memory.value(QStringLiteral("supersededBy")).toString();
        if (!replacedBy.isEmpty()) {
            const auto row = database.prepare(QStringLiteral("SELECT content FROM memories WHERE id = ?")).bind(1, replacedBy).one();
            memory.insert(QStringLiteral("replacedByContent"), row ? row->value(QStringLiteral("content")).toString() : QString());
        }
        memory.insert(QStringLiteral("sourceSummary"), QVariantMap{
            {QStringLiteral("chatId"), chatId},
            {QStringLiteral("chatTitle"), chatTitles.value(chatId)},
            {QStringLiteral("excerpt"), excerpt},
            {QStringLiteral("messages"), messages},
        });
        result.append(memory);
    }
    return result;
}
}

MemoryInspectorStore::MemoryInspectorStore(QObject *parent)
    : QObject(parent)
{
}

void MemoryInspectorStore::setView(const QString &view)
{
    if (view == m_view) {
        return;
    }
    m_view = view;
    reload();
}

void MemoryInspectorStore::setQuery(const QString &query)
{
    if (query == m_query) {
        return;
    }
    m_query = query;
    reload();
}

void MemoryInspectorStore::load(const QString &hatId)
{
    m_hatId = hatId;
    reload();
}

void MemoryInspectorStore::reload()
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return;
    }
    try {
        CoreDatabase &database = core->reader();
        QVariantMap filter{{QStringLiteral("status"), statusFor(m_view)}, {QStringLiteral("query"), m_query}};
        if (!m_hatId.isEmpty()) {
            filter.insert(QStringLiteral("hatId"), m_hatId);
        }
        // Facts, rules and plans first; conversation summaries after them.
        QVariantList listed = described(database, Memory::list(database, filter));
        std::stable_partition(listed.begin(), listed.end(), [](const QVariant &value) {
            return value.toMap().value(QStringLiteral("kind")).toString() != QStringLiteral("episodic");
        });
        m_memories = listed;
        const QVariantMap stats = Memory::stats(database, m_hatId);
        m_counts = {
            {QStringLiteral("current"), stats.value(QStringLiteral("active")).toInt()},
            {QStringLiteral("replaced"), stats.value(QStringLiteral("superseded")).toInt()},
            {QStringLiteral("archived"), stats.value(QStringLiteral("archived")).toInt()},
        };
        const bool enabled = Memory::formationEnabled(database);
        if (enabled != m_formationEnabled) {
            m_formationEnabled = enabled;
            emit formationEnabledChanged();
        }
    } catch (const std::exception &error) {
        setError(QString::fromUtf8(error.what()));
    }
    emit memoriesChanged();
}

QVariantList MemoryInspectorStore::history(const QString &id) const
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return {};
    }
    try {
        return described(core->reader(), Memory::history(core->reader(), id));
    } catch (const std::exception &) {
        return {};
    }
}

void MemoryInspectorStore::mutate(Job job, const char *operation)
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

void MemoryInspectorStore::correct(const QString &id, const QString &content)
{
    mutate([id, content](CoreDatabase &database) { return QVariant(Memory::correct(database, id, content)); }, "memory-correct");
}

void MemoryInspectorStore::archive(const QString &id)
{
    mutate([id](CoreDatabase &database) {
        Memory::archive(database, id);
        return QVariant();
    }, "memory-archive");
}

void MemoryInspectorStore::restore(const QString &id)
{
    mutate([id](CoreDatabase &database) {
        Memory::restore(database, id);
        return QVariant();
    }, "memory-restore");
}

void MemoryInspectorStore::review(const QString &id, const QString &reviewStatus)
{
    mutate([id, reviewStatus](CoreDatabase &database) {
        Memory::review(database, id, reviewStatus);
        return QVariant();
    }, "memory-review");
}

void MemoryInspectorStore::forget(const QString &id)
{
    mutate([id](CoreDatabase &database) {
        Memory::forget(database, id);
        return QVariant();
    }, "memory-forget");
}

void MemoryInspectorStore::setFormationEnabled(bool enabled)
{
    m_formationEnabled = enabled;
    emit formationEnabledChanged();
    mutate([enabled](CoreDatabase &database) {
        Memory::setFormationEnabled(database, enabled);
        return QVariant();
    }, "memory-formation-setting");
}

void MemoryInspectorStore::clearError()
{
    if (!m_errorMessage.isEmpty()) {
        m_errorMessage.clear();
        emit errorMessageChanged();
    }
}

void MemoryInspectorStore::setError(const QString &message)
{
    m_errorMessage = message;
    emit errorMessageChanged();
}
