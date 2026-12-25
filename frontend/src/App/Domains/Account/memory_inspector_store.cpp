#include "memory_inspector_store.h"

#include "memory_presentation.h"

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
        QVariantList listed = MemoryPresentation::described(database, Memory::list(database, filter));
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
        return MemoryPresentation::described(core->reader(), Memory::history(core->reader(), id));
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
