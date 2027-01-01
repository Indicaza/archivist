#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QThread>
#include <QVariantMap>
#include <functional>

class CoreDatabase;

namespace Retrieval
{
class SemanticIndexWorker;

// The app's handle on semantic indexing (QML singleton "SemanticIndex").
//
// Indexing runs on its own "ArchivistEmbeddings" thread with its own database
// connection and network manager, so neither the UI nor chat streams wait on
// it. Every call here returns at once; status arrives through statusChanged()
// and status(libraryId).
//
// Semantic indexing may send Library text to an external provider, so it is
// off for every Library until the user enables it for that Library, and a
// Library's conversation memories need their own consent.
class SemanticIndexService final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    // Bumped on every status change so QML bindings re-read status().
    Q_PROPERTY(int revision READ revision NOTIFY statusChanged)
    Q_PROPERTY(QString model READ model CONSTANT)
    // Where text goes to be embedded (EmbeddingConfig::destination), and
    // how to name it to a person ("OpenAI", "a model on this computer").
    Q_PROPERTY(QString provider READ provider CONSTANT)
    Q_PROPERTY(QString destination READ destination CONSTANT)
    Q_PROPERTY(QString destinationLabel READ destinationLabel CONSTANT)
    Q_PROPERTY(bool staysOnDevice READ staysOnDevice CONSTANT)

public:
    explicit SemanticIndexService(QObject *parent = nullptr);
    ~SemanticIndexService() override;

    // Starts the indexing thread, re-queues interrupted jobs and syncs the
    // enabled Libraries.
    bool start(const QString &databasePath);
    void stop();

    [[nodiscard]] bool ready() const { return m_ready; }
    [[nodiscard]] int revision() const { return m_revision; }
    [[nodiscard]] QString model() const;
    [[nodiscard]] QString provider() const;
    [[nodiscard]] QString destination() const;
    [[nodiscard]] QString destinationLabel() const;
    [[nodiscard]] bool staysOnDevice() const;

    // The latest known status (see EmbeddingIndex::libraryStatus), plus
    // keyConfigured. Empty until the first refresh for that Library arrives;
    // asking schedules one.
    Q_INVOKABLE QVariantMap status(const QString &libraryId);
    Q_INVOKABLE void refresh(const QString &libraryId);

    Q_INVOKABLE void enable(const QString &libraryId);
    // Automatic enabling: `authorized` is checked in the transaction that
    // records consent (EmbeddingIndexer::enable).
    void enableAuthorized(const QString &libraryId, std::function<bool(CoreDatabase &database, const QString &destination)> authorized);
    Q_INVOKABLE void disable(const QString &libraryId);
    Q_INVOKABLE void pause(const QString &libraryId);
    Q_INVOKABLE void resume(const QString &libraryId);
    Q_INVOKABLE void cancel(const QString &libraryId);
    // Picks up file changes (after a scan, a save, an AI edit).
    Q_INVOKABLE void sync(const QString &libraryId);
    // Tries the inputs the provider refused again.
    Q_INVOKABLE void retrySkipped(const QString &libraryId);
    // A chat is streaming: no new background request starts.
    void setInteractiveBusy(bool busy);
    // Background settings changed (concurrency, batch size, yielding).
    void applyBackgroundSettings();
    // Consent for this Library's conversation memories to be embedded at
    // the current destination (files' consent never covers them).
    Q_INVOKABLE void setMemoryConsent(const QString &libraryId, bool granted);

    // Settings > Embeddings (embedding_settings.h): {stored, running{provider,
    // model, dimensions, destination}, environmentOverrides, pendingRestart}.
    Q_INVOKABLE QVariantMap embeddingSettings();
    // Stores the choice; it applies on the next start. -> {ok, error, restartNeeded}
    Q_INVOKABLE QVariantMap saveEmbeddingSettings(const QVariantMap &input);

signals:
    void readyChanged();
    void statusChanged(const QString &libraryId);
    // A Library's indexing job finished with nothing left to embed.
    void libraryIndexed(const QString &libraryId);

private:
    void onStatus(const QString &libraryId, const QVariantMap &status);

    QThread m_thread;
    QPointer<SemanticIndexWorker> m_worker;
    QHash<QString, QVariantMap> m_status;
    QString m_databasePath;
    bool m_ready = false;
    int m_revision = 0;
};
}
