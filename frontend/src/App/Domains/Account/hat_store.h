#pragma once

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

class CoreDatabase;

// Hats and what Archivist knows about the person, for the profile menu and
// the Hat editor (Core: UserIntelligence). Reads go through the UI-thread
// reader; every change is one write job, then a refresh.
class HatStore final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(QVariantList hats READ hats NOTIFY hatsChanged)
    Q_PROPERTY(QVariantList archivedHats READ archivedHats NOTIFY hatsChanged)
    Q_PROPERTY(QString activeHatId READ activeHatId NOTIFY hatsChanged)
    Q_PROPERTY(QVariantMap activeHat READ activeHat NOTIFY hatsChanged)
    // {about, workingStyle, communication, settings {learningEnabled}}
    Q_PROPERTY(QVariantMap profile READ profile NOTIFY profileChanged)
    Q_PROPERTY(bool learningEnabled READ learningEnabled NOTIFY profileChanged)
    // Observations of the Hat last passed to loadObservations (with the
    // global ones), including rejected and archived.
    Q_PROPERTY(QVariantList observations READ observations NOTIFY observationsChanged)
    Q_PROPERTY(QString observationsHatId READ observationsHatId NOTIFY observationsChanged)
    // Suggestions waiting for review in the active Hat (and global).
    Q_PROPERTY(int pendingSuggestions READ pendingSuggestions NOTIFY observationsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    // "" | "learning" | a short result line after a pass.
    Q_PROPERTY(QString learningStatus READ learningStatus NOTIFY learningStatusChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    // Bumps on every refresh, so bindings that call chatHat() re-read.
    Q_PROPERTY(int revision READ revision NOTIFY hatsChanged)

public:
    explicit HatStore(QObject *parent = nullptr);

    [[nodiscard]] QVariantList hats() const { return m_hats; }
    [[nodiscard]] QVariantList archivedHats() const { return m_archivedHats; }
    [[nodiscard]] QString activeHatId() const { return m_activeHatId; }
    [[nodiscard]] QVariantMap activeHat() const;
    [[nodiscard]] QVariantMap profile() const { return m_profile; }
    [[nodiscard]] bool learningEnabled() const;
    [[nodiscard]] QVariantList observations() const { return m_observations; }
    [[nodiscard]] QString observationsHatId() const { return m_observationsHatId; }
    [[nodiscard]] int pendingSuggestions() const { return m_pendingSuggestions; }
    [[nodiscard]] bool busy() const { return m_busy; }
    [[nodiscard]] QString learningStatus() const { return m_learningStatus; }
    [[nodiscard]] QString errorMessage() const { return m_errorMessage; }
    [[nodiscard]] int revision() const { return m_revision; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE QVariantMap hatById(const QString &hatId) const;
    // The icon names a Hat can use (AppIcon names), and the colours.
    Q_INVOKABLE QStringList iconChoices() const;
    Q_INVOKABLE QStringList colorChoices() const;
    Q_INVOKABLE QVariantMap limits() const;

    Q_INVOKABLE void createHat(const QVariantMap &input);
    Q_INVOKABLE void updateHat(const QString &hatId, const QVariantMap &input);
    Q_INVOKABLE void duplicateHat(const QString &hatId);
    Q_INVOKABLE void archiveHat(const QString &hatId);
    Q_INVOKABLE void restoreHat(const QString &hatId);
    Q_INVOKABLE void deleteHat(const QString &hatId);
    Q_INVOKABLE void setActiveHat(const QString &hatId);
    // The Hat a conversation uses ("" when it has none).
    Q_INVOKABLE QString chatHat(const QString &chatId) const;
    // Wear a Hat from inside a conversation: it becomes the active Hat and
    // this conversation's Hat for its next replies.
    Q_INVOKABLE void wearInChat(const QString &chatId, const QString &hatId);
    // Copies a picture the person chose into the profile's hat-images folder
    // and returns its stored name ("" and errorMessage on failure).
    Q_INVOKABLE QString importImage(const QUrl &file);
    // The Hat picker is one dialog, opened from the profile menu and the
    // composer; chatId is the conversation it was opened from, if any.
    Q_INVOKABLE void openPicker(const QString &chatId = QString());

    Q_INVOKABLE void updateProfile(const QVariantMap &input);
    Q_INVOKABLE void setLearningEnabled(bool enabled);

    Q_INVOKABLE void loadObservations(const QString &hatId);
    Q_INVOKABLE void setObservationStatus(const QString &id, const QString &status);
    Q_INVOKABLE void editObservation(const QString &id, const QString &content);
    // scope: "global" | "hat"
    Q_INVOKABLE void setObservationScope(const QString &id, const QString &scope, const QString &hatId);
    Q_INVOKABLE void addObservation(const QString &hatId, const QString &category, const QString &content);
    Q_INVOKABLE void deleteObservation(const QString &id);
    Q_INVOKABLE void clearLearned(const QString &hatId);
    Q_INVOKABLE void learnNow(const QString &hatId);
    Q_INVOKABLE void clearError();

    // From AIRuntime::learningEvent.
    void handleLearningEvent(const QVariantMap &event);

signals:
    void hatsChanged();
    void profileChanged();
    void observationsChanged();
    void busyChanged();
    void learningStatusChanged();
    void errorMessageChanged();
    void hatCreated(const QVariantMap &hat);
    void hatSaved(const QVariantMap &hat);
    void hatSwitched(const QVariantMap &hat);
    void hatDeleted(const QString &hatId);
    void pickerRequested(const QString &chatId);

private:
    using Job = std::function<QVariant(CoreDatabase &)>;
    void mutate(Job job, std::function<void(const QVariant &)> done = {}, const char *operation = "hat-change");
    void setError(const QString &message);
    void setLearningStatus(const QString &status);
    void countPending();
    [[nodiscard]] QString imagesDirectory() const;
    QVariantList withImageUrls(const QVariantList &hats) const;
    void removeUnusedImages();

    QVariantList m_hats;
    QVariantList m_archivedHats;
    QString m_activeHatId;
    QVariantMap m_profile;
    QVariantList m_observations;
    QString m_observationsHatId;
    int m_pendingSuggestions = 0;
    bool m_busy = false;
    QString m_learningStatus;
    QString m_errorMessage;
    int m_revision = 0;
};
