#pragma once

#include "context_contracts.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>

// Local text files a person attached to one message (the composer's
// paperclip, a drop or a folder review). They are read once, when the
// message is sent, and go to the model as untrusted reference material for
// that turn only:
//
//   - only the files the person chose are read; no parent folder is scanned
//     or imported, and nothing grants the Agent access to the folder;
//   - the provider sees each file's name and text, never its folder path;
//   - the stored message keeps only metadata (name, local path, size and
//     what reached the model), never the text, so the next turn doesn't
//     resend it and Retry can read the files again;
//   - Context Assembly budgets them like any attachment, so a file that
//     doesn't fit is truncated or omitted and the message says so.
namespace TurnFiles
{
// Intake limits: what may be read at all. What reaches the model is the
// Context budget's call (see budgetTokens).
inline constexpr int maximumFiles = 20;
inline constexpr qint64 maximumFileBytes = 1024 * 1024;
inline constexpr qint64 maximumTotalBytes = 4 * 1024 * 1024;

struct File
{
    QString name;  // file name only; what the model sees
    QString path;  // absolute local path; stays on this computer
    qint64 bytes = 0;
    QString text;
};

// Why one file (a file: URL or an absolute path) can't be attached, or an
// empty string when it can. Checks what can be known without reading it all:
// a local regular file, not a link or folder, within the per-file limit, and
// no NUL bytes at its start. `read` checks the rest when the message is sent.
// Fills `name`, `path` and `bytes` of `file` when it can be attached.
[[nodiscard]] QString check(const QString &value, File *file = nullptr);

// Reads the files (file: URLs or absolute paths). Throws CoreError naming
// the first file that can't be used and why: not a local file, a folder or a
// link, unreadable, not UTF-8 text, or over the limits above.
[[nodiscard]] QList<File> read(const QStringList &files);

// The Context budget for this turn's files: half of what the Agent's budget
// leaves after its response reserve, and never less than its own
// attachment allowance. Explicitly attached files outrank retrieval, but
// can't crowd out the request and the conversation.
[[nodiscard]] int budgetTokens(int totalTokens, int responseReserve, int attachmentTokens);

// One Attachment item per file, in the order chosen. `perFileTokens` cuts a
// longer file and marks it truncated.
[[nodiscard]] QList<Context::ContextItem> items(const QList<File> &files, const QString &chatId, const QString &messageId, int perFileTokens);

// The metadata the user message keeps: [{name, path, bytes}], plus what
// reached the model once the turn is assembled (`status`: included,
// truncated or omitted, and `reason`). Never the text.
[[nodiscard]] QVariantList metadata(const QList<File> &files);
} // namespace TurnFiles
