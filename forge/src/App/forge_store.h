#pragma once

// The window's view of Forge (FORGE.md#the-window). It wraps the same
// Forge::Service the command line uses, runs every call off the UI thread,
// and hands the results to QML as plain maps and lists. It keeps no state
// of its own beyond what's on screen: the Forge home is the truth, and the
// store re-reads it when it changes.

#include "Core/forge_service.h"

#include <QFileSystemWatcher>
#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <QVariant>

class ForgeStore : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap status READ status NOTIFY statusChanged)
    Q_PROPERTY(QVariantList installations READ installations NOTIFY statusChanged)
    Q_PROPERTY(QVariantMap stable READ stable NOTIFY statusChanged)
    Q_PROPERTY(QVariantList activeOperations READ activeOperations NOTIFY statusChanged)
    Q_PROPERTY(QVariantList recentOperations READ recentOperations NOTIFY statusChanged)
    Q_PROPERTY(QVariantList recovery READ recovery NOTIFY statusChanged)
    Q_PROPERTY(QVariantList pendingApprovals READ pendingApprovals NOTIFY statusChanged)
    Q_PROPERTY(bool loaded READ loaded NOTIFY statusChanged)
    Q_PROPERTY(QString selectedId READ selectedId WRITE select NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap selected READ selected NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap comparison READ comparison NOTIFY comparisonChanged)
    Q_PROPERTY(QString selectedOperationId READ selectedOperationId WRITE selectOperation NOTIFY operationChanged)
    Q_PROPERTY(QVariantMap selectedOperation READ selectedOperation NOTIFY operationChanged)
    Q_PROPERTY(QString operationLog READ operationLog NOTIFY operationChanged)
    Q_PROPERTY(QVariantList sources READ sources NOTIFY sourcesChanged)
    Q_PROPERTY(bool sourcesLoading READ sourcesLoading NOTIFY sourcesChanged)
    Q_PROPERTY(QVariantMap resolvedSource READ resolvedSource NOTIFY sourcesChanged)
    Q_PROPERTY(QVariantMap storage READ storage NOTIFY storageChanged)
    Q_PROPERTY(QVariantMap cleanupPlan READ cleanupPlan NOTIFY storageChanged)
    Q_PROPERTY(bool storageLoading READ storageLoading NOTIFY storageChanged)
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY settingsChanged)
    Q_PROPERTY(QString home READ home CONSTANT)

public:
    explicit ForgeStore(Forge::Home home, QObject *parent = nullptr);
    ~ForgeStore() override;

    [[nodiscard]] QVariantMap status() const { return m_status; }
    [[nodiscard]] QVariantList installations() const { return m_status.value(QStringLiteral("installations")).toList(); }
    [[nodiscard]] QVariantMap stable() const { return m_status.value(QStringLiteral("stable")).toMap(); }
    [[nodiscard]] QVariantList activeOperations() const { return m_status.value(QStringLiteral("activeOperations")).toList(); }
    [[nodiscard]] QVariantList recentOperations() const { return m_status.value(QStringLiteral("recentOperations")).toList(); }
    [[nodiscard]] QVariantList recovery() const { return m_status.value(QStringLiteral("recovery")).toList(); }
    [[nodiscard]] QVariantList pendingApprovals() const { return m_status.value(QStringLiteral("pendingApprovals")).toList(); }
    [[nodiscard]] bool loaded() const { return !m_status.isEmpty(); }
    [[nodiscard]] QString selectedId() const { return m_selectedId; }
    [[nodiscard]] QVariantMap selected() const { return m_selected; }
    [[nodiscard]] QVariantMap comparison() const { return m_comparison; }
    [[nodiscard]] QString selectedOperationId() const { return m_operationId; }
    [[nodiscard]] QVariantMap selectedOperation() const { return m_operation; }
    [[nodiscard]] QString operationLog() const { return m_log; }
    [[nodiscard]] QVariantList sources() const { return m_sources; }
    [[nodiscard]] bool sourcesLoading() const { return m_sourcesLoading; }
    [[nodiscard]] QVariantMap resolvedSource() const { return m_resolved; }
    [[nodiscard]] QVariantMap storage() const { return m_storage; }
    [[nodiscard]] QVariantMap cleanupPlan() const { return m_cleanupPlan; }
    [[nodiscard]] bool storageLoading() const { return m_storageLoading; }
    [[nodiscard]] QVariantMap settings() const { return m_settings; }
    [[nodiscard]] QString home() const { return m_home.root(); }

    void select(const QString &id);
    void selectOperation(const QString &id);

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void loadSources(const QString &filter = {});
    Q_INVOKABLE void fetchSources();
    Q_INVOKABLE void resolve(const QString &spec);
    Q_INVOKABLE void loadStorage();
    Q_INVOKABLE void loadComparison(const QString &candidate, const QString &baseline = {});
    Q_INVOKABLE void loadSettings();

    // Actions. Each one reports back through actionFinished(action, response).
    Q_INVOKABLE void build(const QString &spec, const QString &channel, const QString &label, bool verify);
    Q_INVOKABLE void verify(const QString &id, bool lab = true);
    Q_INVOKABLE void launch(const QString &id);
    Q_INVOKABLE void stop(const QString &id);
    Q_INVOKABLE void cancel(const QString &operationId);
    // The window's confirmation dialogs are the person's approval.
    Q_INVOKABLE void promote(const QString &id, bool stopStable, bool launchAfter, const QString &reason);
    Q_INVOKABLE void rollback(const QString &id, bool stopStable, bool launchAfter, const QString &reason);
    Q_INVOKABLE void recover(const QString &operationId);
    Q_INVOKABLE void importDevelopmentData(const QString &database, bool replace);
    Q_INVOKABLE void decide(const QString &approvalId, bool approve);
    Q_INVOKABLE void cleanup(const QStringList &items);
    Q_INVOKABLE void remove(const QString &id);
    Q_INVOKABLE void setPinned(const QString &id, bool pinned);
    Q_INVOKABLE void updateSettings(const QVariantMap &changes);

    Q_INVOKABLE QString diagnosticsText(const QString &id);
    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE void revealPath(const QString &path);
    Q_INVOKABLE QString formatBytes(double bytes) const;
    Q_INVOKABLE QString formatDuration(double milliseconds) const;
    Q_INVOKABLE QString relativeTime(const QString &iso) const;

signals:
    void statusChanged();
    void selectionChanged();
    void comparisonChanged();
    void operationChanged();
    void sourcesChanged();
    void storageChanged();
    void settingsChanged();
    void actionFinished(const QString &action, const QVariantMap &response);

private:
    using Call = std::function<QJsonObject(Forge::Service &)>;
    void run(Call call, std::function<void(const QJsonObject &)> done);
    void act(const QString &action, Call call);
    void scheduleRefresh(int delayMs = 150);
    void loadSelected();
    void loadOperation();
    void watchHome();

    Forge::Home m_home;
    Forge::Actor m_actor;
    QThreadPool m_pool;
    QFileSystemWatcher m_watcher;
    QTimer m_poll;
    QTimer m_debounce;
    bool m_statusInFlight = false;
    bool m_statusAgain = false;
    QVariantMap m_status;
    QString m_selectedId;
    QVariantMap m_selected;
    QVariantMap m_comparison;
    QString m_operationId;
    QVariantMap m_operation;
    QString m_log;
    QVariantList m_sources;
    bool m_sourcesLoading = false;
    QVariantMap m_resolved;
    QVariantMap m_storage;
    QVariantMap m_cleanupPlan;
    bool m_storageLoading = false;
    QVariantMap m_settings;
    quint64 m_generation = 0;
};
