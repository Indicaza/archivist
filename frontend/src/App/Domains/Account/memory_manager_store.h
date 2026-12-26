#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

class CoreDatabase;

// The Memory view (archivist.memory): every memory Archivist keeps, across
// Agents, Hats and Libraries, with what needs a person and the controls for
// forming, using and sending memories. Reads go through the UI-thread
// reader; every change is one write job, then a reload. The Hat editor's
// own list (MemoryInspectorStore) is separate, so neither moves the
// other's filters.
class MemoryManagerStore final : public QObject
{
    Q_OBJECT

    // {view: current|replaced|archived|attention, agentId, hatId, libraryId,
    //  kind, origin, period: ""|week|month|year, query}
    Q_PROPERTY(QVariantMap filter READ filter NOTIFY changed)
    // The memories under the filter (newest change first), described as the
    // Hat editor's list describes them (MemoryPresentation).
    Q_PROPERTY(QVariantList memories READ memories NOTIFY changed)
    // {current, replaced, archived, attention} under the filter.
    Q_PROPERTY(QVariantMap counts READ counts NOTIFY changed)
    // {agents, hats, libraries, kinds, origins: [{id, name, count}]}
    Q_PROPERTY(QVariantMap facets READ facets NOTIFY changed)
    // What needs a person, newest first: [{id, type (duplicate-memory |
    // stale-memory | memory-conflict | relationship-suggestion), findingId,
    // libraryId, libraryName, title, detail, pageTitle, memories: [described
    // memory]}]. Duplicates found now and not yet recorded have no findingId.
    Q_PROPERTY(QVariantList attention READ attention NOTIFY changed)
    // {formation {enabled, strategy, where: device|openai, localModel,
    //  cloudModel, cloudConsented, dailyRequestLimit, usage {day, requests,
    //  inputTokens, outputTokens (null when unreported), unreportedRequests}},
    //  pauses: [{id, startedAt, endedAt, includedAt}],
    //  agents: [{id, name, readsMemories, memoryUse: on|off|unsupported}],
    //  libraries: [{id, name, memories, searchable}]}
    Q_PROPERTY(QVariantMap controls READ controls NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    explicit MemoryManagerStore(QObject *parent = nullptr);

    [[nodiscard]] QVariantMap filter() const { return m_filter; }
    [[nodiscard]] QVariantList memories() const { return m_memories; }
    [[nodiscard]] QVariantMap counts() const { return m_counts; }
    [[nodiscard]] QVariantMap facets() const { return m_facets; }
    [[nodiscard]] QVariantList attention() const { return m_attention; }
    [[nodiscard]] QVariantMap controls() const { return m_controls; }
    [[nodiscard]] bool busy() const { return m_busy; }
    [[nodiscard]] QString errorMessage() const { return m_errorMessage; }

    Q_INVOKABLE void reload();
    Q_INVOKABLE void setFilter(const QString &key, const QString &value);
    Q_INVOKABLE void clearFilters();
    Q_INVOKABLE QVariantList history(const QString &id) const;

    Q_INVOKABLE void correct(const QString &id, const QString &content);
    Q_INVOKABLE void archive(const QString &id);
    Q_INVOKABLE void restore(const QString &id);
    Q_INVOKABLE void forget(const QString &id);

    // Needs attention. keepOne: the others in the group are set aside (kept
    // in history), and the finding is closed.
    Q_INVOKABLE void keepOne(const QString &attentionId, const QString &keepId);
    // Archive the memories a finding names and close it.
    Q_INVOKABLE void setAsideFinding(const QString &attentionId);
    // "Still right" / "Not the same": closed, and not asked again.
    Q_INVOKABLE void dismiss(const QString &attentionId);

    // Global: remembering on or off (a pause opens or closes).
    Q_INVOKABLE void setFormationEnabled(bool enabled);
    // static | adaptive | every (local or cloud by `where`).
    Q_INVOKABLE void setFormationMethod(const QString &method);
    // device | openai; openai needs consent, given here by the person.
    Q_INVOKABLE void setFormationModel(const QString &where, const QString &model, bool consent);
    Q_INVOKABLE void setDailyRequestLimit(int limit);
    // A paused period's messages become readable by formation.
    Q_INVOKABLE void includePause(const QString &pauseId);

    Q_INVOKABLE void clearError();

signals:
    void changed();
    void busyChanged();
    void errorMessageChanged();

private:
    using Job = std::function<QVariant(CoreDatabase &)>;
    void mutate(Job job, const char *operation);
    void setError(const QString &message);
    [[nodiscard]] QVariantMap attentionItem(const QString &id) const;
    [[nodiscard]] QVariantMap coreFilter() const;

    QVariantMap m_filter{{QStringLiteral("view"), QStringLiteral("current")}};
    QVariantList m_memories;
    QVariantMap m_counts;
    QVariantMap m_facets;
    QVariantList m_attention;
    QVariantMap m_controls;
    bool m_busy = false;
    QString m_errorMessage;
};
