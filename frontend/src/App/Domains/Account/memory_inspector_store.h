#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

class CoreDatabase;

// What Archivist remembers from conversations (Core: Memory), for the Hat
// editor: list, search, correct, archive, restore and forget memories, and
// turn forming them on or off. Reads go through the UI-thread reader; every
// change is one write job, then a reload.
class MemoryInspectorStore final : public QObject
{
    Q_OBJECT

    // The memories of the Hat last passed to load() ("" = every Hat), in the
    // current view, newest change first. Each carries agentName and
    // sourceSummary {chatTitle, excerpt, messages} besides the Core fields.
    Q_PROPERTY(QVariantList memories READ memories NOTIFY memoriesChanged)
    Q_PROPERTY(QString hatId READ hatId NOTIFY memoriesChanged)
    // "current" | "replaced" | "archived"
    Q_PROPERTY(QString view READ view WRITE setView NOTIFY memoriesChanged)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY memoriesChanged)
    // {current, replaced, archived} for the loaded Hat.
    Q_PROPERTY(QVariantMap counts READ counts NOTIFY memoriesChanged)
    Q_PROPERTY(bool formationEnabled READ formationEnabled NOTIFY formationEnabledChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    explicit MemoryInspectorStore(QObject *parent = nullptr);

    [[nodiscard]] QVariantList memories() const { return m_memories; }
    [[nodiscard]] QString hatId() const { return m_hatId; }
    [[nodiscard]] QString view() const { return m_view; }
    [[nodiscard]] QString query() const { return m_query; }
    [[nodiscard]] QVariantMap counts() const { return m_counts; }
    [[nodiscard]] bool formationEnabled() const { return m_formationEnabled; }
    [[nodiscard]] bool busy() const { return m_busy; }
    [[nodiscard]] QString errorMessage() const { return m_errorMessage; }

    void setView(const QString &view);
    void setQuery(const QString &query);

    Q_INVOKABLE void load(const QString &hatId);
    Q_INVOKABLE void reload();
    // The revisions and replacements around one memory, oldest first.
    Q_INVOKABLE QVariantList history(const QString &id) const;

    // The person's correction becomes a new revision; the old one is kept
    // in history.
    Q_INVOKABLE void correct(const QString &id, const QString &content);
    Q_INVOKABLE void archive(const QString &id);
    Q_INVOKABLE void restore(const QString &id);
    // approved | rejected | unreviewed
    Q_INVOKABLE void review(const QString &id, const QString &reviewStatus);
    // Deletes it and everything derived from it (search row, vectors).
    Q_INVOKABLE void forget(const QString &id);
    Q_INVOKABLE void setFormationEnabled(bool enabled);
    Q_INVOKABLE void clearError();

signals:
    void memoriesChanged();
    void formationEnabledChanged();
    void busyChanged();
    void errorMessageChanged();

private:
    using Job = std::function<QVariant(CoreDatabase &)>;
    void mutate(Job job, const char *operation);
    void setError(const QString &message);

    QVariantList m_memories;
    QString m_hatId;
    QString m_view = QStringLiteral("current");
    QString m_query;
    QVariantMap m_counts;
    bool m_formationEnabled = true;
    bool m_busy = false;
    QString m_errorMessage;
};
