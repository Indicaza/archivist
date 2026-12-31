#pragma once

#include "Core/Domains/Chats/chat_drafts.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

class QSettings;

// Unsent composer text, kept per conversation and across restarts, and
// the files staged for the next message of each conversation.
//
// Every composer (Home, the compact bubble, the docked composer) reads and
// writes the same draft and the same staged files, so switching between
// them never loses or duplicates anything. Staged files are kept in memory
// only: they're paths on this computer, checked when added and read once
// when the message is sent (TurnFiles). Sending clears them; a send that
// fails puts the text and files back (restoreUnsent).
//
// The composer reads the selected chat's draft when the selection changes
// and writes back as the person types. Saving is debounced; a pending save
// is flushed on destruction.
class ChatDraftStore : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY draftsChanged)
    // Bumps on any change to staged files, for QML bindings.
    Q_PROPERTY(int attachmentRevision READ attachmentRevision NOTIFY attachmentsChanged)
    // The file pickers' filters, the same in every composer.
    Q_PROPERTY(QStringList fileFilters READ fileFilters CONSTANT)

public:
    // The key for text typed while no conversation is selected.
    static inline const QString NoChatKey = QStringLiteral("none");

    explicit ChatDraftStore(QSettings *settings = nullptr, QObject *parent = nullptr);
    ~ChatDraftStore() override;

    [[nodiscard]] int count() const;

    Q_INVOKABLE QString draft(const QString &chatId) const;
    Q_INVOKABLE bool hasDraft(const QString &chatId) const;
    Q_INVOKABLE void setDraft(const QString &chatId, const QString &text);
    Q_INVOKABLE void clearDraft(const QString &chatId);
    // Moves the no-chat draft onto a chat that was just created for it.
    // Also moves the staged files.
    Q_INVOKABLE void adoptDraft(const QString &fromChatId, const QString &toChatId);

    [[nodiscard]] int attachmentRevision() const;
    [[nodiscard]] static QStringList fileFilters();
    // [{path, name, bytes}] staged for the chat's next message, in order.
    Q_INVOKABLE QVariantList attachments(const QString &chatId) const;
    // The staged paths, as ChatStore.sendMessage takes them.
    Q_INVOKABLE QStringList attachmentPaths(const QString &chatId) const;
    // Stages local files (file: URLs or paths). Files already staged are
    // skipped. Returns why a file was refused, or an empty string; the
    // usable files are staged either way.
    Q_INVOKABLE QString addAttachments(const QString &chatId, const QVariantList &files);
    Q_INVOKABLE void removeAttachment(const QString &chatId, const QString &path);
    Q_INVOKABLE void clearAttachments(const QString &chatId);
    // A send failed: puts its text back unless something new was typed, and
    // stages its files again.
    Q_INVOKABLE void restoreUnsent(const QString &chatId, const QString &text, const QStringList &files);

    void flush();

signals:
    void draftsChanged();
    void draftChanged(const QString &chatId);
    void attachmentsChanged(const QString &chatId);

private:
    static QString keyFor(const QString &chatId);
    void scheduleSave();
    void load();

    QSettings *m_settings = nullptr;
    bool m_ownsSettings = false;
    Chats::DraftBook m_book;
    QTimer m_saveTimer;
    bool m_dirty = false;
    QHash<QString, QVariantList> m_attachments;
    int m_attachmentRevision = 0;
};
