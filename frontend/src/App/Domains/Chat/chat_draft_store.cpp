#include "App/Domains/Chat/chat_draft_store.h"

#include "Core/Domains/Context/turn_files.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QUrl>
#include <QVariantMap>

namespace
{
const QString SettingsKey = QStringLiteral("chat/drafts");
constexpr int SaveDelayMs = 400;
} // namespace

ChatDraftStore::ChatDraftStore(QSettings *settings, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
{
    if (!m_settings) {
        m_settings = new QSettings();
        m_ownsSettings = true;
    }
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(SaveDelayMs);
    connect(&m_saveTimer, &QTimer::timeout, this, &ChatDraftStore::flush);
    load();
}

ChatDraftStore::~ChatDraftStore()
{
    flush();
    if (m_ownsSettings) {
        delete m_settings;
    }
}

QString ChatDraftStore::keyFor(const QString &chatId)
{
    const QString trimmed = chatId.trimmed();
    return trimmed.isEmpty() ? NoChatKey : trimmed;
}

int ChatDraftStore::count() const
{
    return static_cast<int>(m_book.drafts().size());
}

QString ChatDraftStore::draft(const QString &chatId) const
{
    return m_book.text(keyFor(chatId));
}

bool ChatDraftStore::hasDraft(const QString &chatId) const
{
    return m_book.has(keyFor(chatId));
}

void ChatDraftStore::setDraft(const QString &chatId, const QString &text)
{
    const QString key = keyFor(chatId);
    const bool existed = m_book.has(key);
    if (!m_book.set(key, text)) {
        return;
    }
    scheduleSave();
    emit draftChanged(key);
    if (existed != m_book.has(key)) {
        emit draftsChanged();
    }
}

void ChatDraftStore::clearDraft(const QString &chatId)
{
    const QString key = keyFor(chatId);
    if (!m_book.clear(key)) {
        return;
    }
    scheduleSave();
    emit draftChanged(key);
    emit draftsChanged();
}

void ChatDraftStore::adoptDraft(const QString &fromChatId, const QString &toChatId)
{
    const QString from = keyFor(fromChatId);
    const QString to = keyFor(toChatId);
    if (from != to && m_attachments.contains(from)) {
        m_attachments.insert(to, m_attachments.take(from));
        ++m_attachmentRevision;
        emit attachmentsChanged(from);
        emit attachmentsChanged(to);
    }
    if (!m_book.rename(from, to)) {
        return;
    }
    scheduleSave();
    emit draftChanged(from);
    emit draftChanged(to);
    emit draftsChanged();
}

QStringList ChatDraftStore::fileFilters()
{
    // Any UTF-8 text can be attached (TurnFiles checks); the first filter
    // just puts the usual kinds forward.
    return {
        QStringLiteral("Text, Markdown and code (*.md *.markdown *.txt *.csv *.tsv *.json *.yaml *.yml *.toml *.xml *.html *.css "
                       "*.js *.mjs *.ts *.tsx *.jsx *.qml *.py *.rb *.go *.rs *.java *.kt *.swift *.c *.cc *.cpp *.h *.hpp *.cs "
                       "*.sh *.sql *.rst *.tex *.log)"),
        QStringLiteral("All files (*)"),
    };
}

int ChatDraftStore::attachmentRevision() const
{
    return m_attachmentRevision;
}

QVariantList ChatDraftStore::attachments(const QString &chatId) const
{
    return m_attachments.value(keyFor(chatId));
}

QStringList ChatDraftStore::attachmentPaths(const QString &chatId) const
{
    QStringList paths;
    for (const QVariant &value : m_attachments.value(keyFor(chatId))) {
        paths.append(value.toMap().value(QStringLiteral("path")).toString());
    }
    return paths;
}

QString ChatDraftStore::addAttachments(const QString &chatId, const QVariantList &files)
{
    const QString key = keyFor(chatId);
    QVariantList list = m_attachments.value(key);
    qint64 total = 0;
    QStringList paths;
    for (const QVariant &value : list) {
        const QVariantMap entry = value.toMap();
        total += entry.value(QStringLiteral("bytes")).toLongLong();
        paths.append(entry.value(QStringLiteral("path")).toString());
    }

    QString problem;
    bool changed = false;
    for (const QVariant &value : files) {
        const QString raw = value.toUrl().isValid() && value.typeId() == QMetaType::QUrl
            ? value.toUrl().toString()
            : value.toString();
        TurnFiles::File file;
        const QString why = TurnFiles::check(raw, &file);
        if (!why.isEmpty()) {
            problem = problem.isEmpty() ? why : problem;
            continue;
        }
        if (paths.contains(file.path)) {
            continue;
        }
        if (list.size() >= TurnFiles::maximumFiles) {
            problem = QStringLiteral("One message can carry at most %1 files.").arg(TurnFiles::maximumFiles);
            break;
        }
        if (total + file.bytes > TurnFiles::maximumTotalBytes) {
            problem = QStringLiteral("%1 doesn't fit: one message's files can add up to %2 MiB.")
                .arg(file.name)
                .arg(TurnFiles::maximumTotalBytes / (1024 * 1024));
            continue;
        }
        total += file.bytes;
        paths.append(file.path);
        list.append(QVariantMap{
            {QStringLiteral("path"), file.path},
            {QStringLiteral("name"), file.name},
            {QStringLiteral("bytes"), file.bytes},
        });
        changed = true;
    }

    if (changed) {
        m_attachments.insert(key, list);
        ++m_attachmentRevision;
        emit attachmentsChanged(key);
    }
    return problem;
}

void ChatDraftStore::removeAttachment(const QString &chatId, const QString &path)
{
    const QString key = keyFor(chatId);
    QVariantList list = m_attachments.value(key);
    const qsizetype before = list.size();
    list.removeIf([&path](const QVariant &value) {
        return value.toMap().value(QStringLiteral("path")).toString() == path;
    });
    if (list.size() == before) {
        return;
    }
    if (list.isEmpty()) {
        m_attachments.remove(key);
    } else {
        m_attachments.insert(key, list);
    }
    ++m_attachmentRevision;
    emit attachmentsChanged(key);
}

void ChatDraftStore::clearAttachments(const QString &chatId)
{
    const QString key = keyFor(chatId);
    if (m_attachments.remove(key) == 0) {
        return;
    }
    ++m_attachmentRevision;
    emit attachmentsChanged(key);
}

void ChatDraftStore::restoreUnsent(const QString &chatId, const QString &text, const QStringList &files)
{
    if (draft(chatId).trimmed().isEmpty() && !text.trimmed().isEmpty()) {
        setDraft(chatId, text);
    }
    QVariantList values;
    for (const QString &file : files) {
        values.append(file);
    }
    // A file that's gone since is simply not restored.
    (void)addAttachments(chatId, values);
}

void ChatDraftStore::scheduleSave()
{
    m_dirty = true;
    m_saveTimer.start();
}

void ChatDraftStore::flush()
{
    m_saveTimer.stop();
    if (!m_dirty || !m_settings) {
        return;
    }
    m_dirty = false;
    if (m_book.drafts().isEmpty()) {
        m_settings->remove(SettingsKey);
    } else {
        const QJsonArray array = QJsonArray::fromVariantList(m_book.toVariant());
        m_settings->setValue(
            SettingsKey,
            QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact))
        );
    }
    m_settings->sync();
}

void ChatDraftStore::load()
{
    const QByteArray raw = m_settings->value(SettingsKey).toString().toUtf8();
    if (raw.isEmpty()) {
        return;
    }
    const QJsonDocument document = QJsonDocument::fromJson(raw);
    if (!document.isArray()) {
        return;
    }
    m_book = Chats::DraftBook::fromVariant(document.array().toVariantList());
}
