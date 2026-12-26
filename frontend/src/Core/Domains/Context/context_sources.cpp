#include "context_sources.h"

#include "Core/Domains/Knowledge/knowledge_retrieval.h"
#include "Core/Domains/Memory/memory_admission.h"

#include "Core/Domains/AI/context_compilers.h"
#include "Core/Domains/Retrieval/library_retrieval.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/core_error.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>

using Context::ContextItem;
using Context::EvidenceRef;
using Context::Kind;
using Context::SearchCandidate;
using Context::Trust;

namespace
{
QString metadataString(const QVariantMap &candidate, const char *key)
{
    const QVariant value = candidate.value(QStringLiteral("metadata")).toMap().value(QLatin1String(key));
    return value.typeId() == QMetaType::QString ? value.toString() : QString();
}

int metadataInt(const QVariantMap &candidate, const char *key)
{
    const QVariant value = candidate.value(QStringLiteral("metadata")).toMap().value(QLatin1String(key));
    bool ok = false;
    const double number = value.toDouble(&ok);
    return ok && value.typeId() != QMetaType::QString && std::isfinite(number) ? static_cast<int>(number) : 0;
}

ContextItem messageItem(const QString &chatId, const ContextSources::StoredMessage &message, Kind kind)
{
    ContextItem item;
    item.id = QStringLiteral("%1:%2").arg(Context::kindName(kind), message.id);
    item.kind = kind;
    item.role = message.role;
    item.content = message.content;
    item.trust = message.role == QStringLiteral("assistant") ? Trust::ModelOutput
        : message.role == QStringLiteral("user")             ? Trust::UserIntent
                                                             : Trust::Untrusted;
    item.ref.sourceType = QStringLiteral("chat-message");
    item.ref.sourceId = message.id;
    item.ref.chatId = chatId;
    item.ref.createdAt = message.createdAt;
    item.ref.producer = QStringLiteral("chat-history");
    item.dedupeKey = item.ref.key();
    return item;
}
}

namespace ContextSources
{
ContextItem currentRequest(const QString &chatId, const StoredMessage &message)
{
    ContextItem item = messageItem(chatId, message, Kind::CurrentRequest);
    item.trust = Trust::UserIntent;
    item.required = true;
    return item;
}

QList<ContextItem> history(const QString &chatId, const QList<StoredMessage> &messages, const QString &currentMessageId)
{
    QList<ContextItem> items;
    int order = 0;

    for (qsizetype index = messages.size() - 1; index >= 0; --index) {
        const StoredMessage &message = messages.at(index);

        if (message.id == currentMessageId || message.content.trimmed().isEmpty()) {
            continue;
        }

        ContextItem item = messageItem(chatId, message, Kind::ConversationHistory);
        item.order = order++;
        items.append(item);
    }

    return items;
}

Attachments attachments(CoreDatabase &database, const QString &chatId, int perFileTokens)
{
    Attachments result;

    for (const QVariant &value : ChatRepository::attachments(database, chatId)) {
        const QVariantMap attachment = value.toMap();
        ContextItem item;
        item.kind = Kind::Attachment;
        item.trust = Trust::Untrusted;
        item.ref.sourceType = QStringLiteral("attachment");
        item.ref.sourceId = attachment.value(QStringLiteral("id")).toString();
        item.ref.libraryId = attachment.value(QStringLiteral("libraryId")).toString();
        item.ref.libraryName = attachment.value(QStringLiteral("libraryName")).toString();
        item.ref.fileId = attachment.value(QStringLiteral("fileId")).toString();
        item.ref.relativePath = attachment.value(QStringLiteral("relativePath")).toString();
        item.ref.chatId = chatId;
        item.ref.producer = QStringLiteral("attachment");
        item.id = QStringLiteral("attachment:") + item.ref.sourceId;
        // A whole attached file covers retrieved excerpts of the same file.
        item.dedupeKey = QStringLiteral("library-file:") + item.ref.fileId;
        item.order = static_cast<int>(result.items.size() + result.unavailable.size());

        if (!item.ref.libraryId.isEmpty()) {
            result.libraryIds.insert(item.ref.libraryId);
        }

        const QString fileStatus = attachment.value(QStringLiteral("fileStatus")).toString();

        if (fileStatus != QStringLiteral("available")) {
            const QString reason = fileStatus == QStringLiteral("missing")
                ? QStringLiteral("The attached file is missing from its Library.")
                : QStringLiteral("The attached file is not currently readable.");
            item.truncatedNote = reason;
            result.unavailable.append({item, Context::Omission::unavailable});
            result.warnings.append(QStringLiteral("Attached file %1 was skipped: %2").arg(item.ref.relativePath, reason));
            continue;
        }

        try {
            const QString content = LibraryFiles::readText(database, item.ref.libraryId, item.ref.fileId)
                                        .value(QStringLiteral("content"))
                                        .toString();
            const qsizetype maximumCharacters = static_cast<qsizetype>(std::max(0, perFileTokens)) * 4;

            if (content.size() > maximumCharacters) {
                item.content = content.left(maximumCharacters);
                item.truncatedNote = QStringLiteral("The file was limited to approximately %1 tokens.").arg(perFileTokens);
            } else {
                item.content = content;
            }

            result.items.append(item);
        } catch (const std::exception &error) {
            QString reason = QString::fromUtf8(error.what());

            if (const auto *coreError = dynamic_cast<const CoreError *>(&error)) {
                reason = coreError->message();
            }

            if (reason.trimmed().isEmpty()) {
                reason = QStringLiteral("The file could not be read.");
            }

            result.unavailable.append({item, Context::Omission::unavailable});
            result.warnings.append(QStringLiteral("Attached file %1 was skipped: %2").arg(item.ref.relativePath, reason));
        }
    }

    return result;
}

void setAsideHistorical(CoreDatabase &database, Retrieval &retrieval, bool keep)
{
    QHash<QString, bool> historical;
    bool anyCurrent = false;
    for (Context::SearchCandidate &candidate : retrieval.candidates) {
        if (candidate.kind != Kind::LibraryEvidence) {
            continue;
        }
        const QString key = candidate.ref.fileId.isEmpty() ? candidate.ref.relativePath : candidate.ref.fileId;
        if (!historical.contains(key)) {
            historical.insert(key, LibraryRetrieval::isHistoricalDocument(database, candidate.ref.fileId, candidate.ref.relativePath));
        }
        if (historical.value(key)) {
            candidate.ref.attributes.insert(QStringLiteral("document-status"), QStringLiteral("historical"));
        } else {
            anyCurrent = true;
        }
    }
    if (keep || !anyCurrent) {
        return;
    }
    QList<Context::SearchCandidate> kept;
    for (const Context::SearchCandidate &candidate : std::as_const(retrieval.candidates)) {
        if (candidate.ref.attributes.value(QStringLiteral("document-status")).toString() == QStringLiteral("historical")) {
            retrieval.setAside.append({candidate, Context::Omission::historical});
        } else {
            kept.append(candidate);
        }
    }
    retrieval.candidates = kept;
}

Retrieval linkedEvidence(CoreDatabase &database, const QString &libraryId, const QString &query, const QList<Context::SearchCandidate> &seeds,
                         int maxSeeds, int maxLinked, bool setAsideHistorical)
{
    Retrieval result;
    if (libraryId.isEmpty() || seeds.isEmpty() || maxLinked <= 0) {
        return result;
    }
    static const QRegularExpression separators(QStringLiteral("[^\\p{L}\\p{N}]+"));
    const QString lowerQuery = query.toLower();
    QSet<QString> present;
    QList<Context::SearchCandidate> ranked;
    for (const Context::SearchCandidate &seed : seeds) {
        if (seed.kind == Kind::LibraryEvidence && !seed.ref.fileId.isEmpty()) {
            present.insert(seed.ref.fileId);
            ranked.append(seed);
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto &left, const auto &right) { return left.score > right.score; });
    QSet<QString> seedFiles;
    int hops = 0;
    for (const Context::SearchCandidate &seed : std::as_const(ranked)) {
        if (seedFiles.contains(seed.ref.fileId)) {
            continue;
        }
        if (seedFiles.size() >= maxSeeds || static_cast<int>(result.candidates.size()) >= maxLinked) {
            break;
        }
        seedFiles.insert(seed.ref.fileId);
        // What the seed is about: its file name, as words ("remote exec").
        const QString stem = QFileInfo(seed.ref.relativePath).completeBaseName().toLower();
        const QStringList words = stem.split(separators, Qt::SkipEmptyParts);
        if (words.isEmpty() || std::all_of(words.cbegin(), words.cend(), [&](const QString &word) { return lowerQuery.contains(word); })) {
            continue; // the request already names it
        }
        const QString name = words.join(QLatin1Char(' '));
        const Retrieval found = libraryEvidence(database, libraryId, name, 4, setAsideHistorical);
        for (Context::SearchCandidate candidate : found.candidates) {
            if (present.contains(candidate.ref.fileId) || !candidate.content.toLower().contains(words.first())) {
                continue;
            }
            present.insert(candidate.ref.fileId);
            candidate.score = seed.score * 0.5;
            candidate.reason = QStringLiteral("names %1 (linked from %2)").arg(name, seed.ref.relativePath);
            candidate.ref.producer = QStringLiteral("library-linked");
            result.candidates.append(candidate);
            ++hops;
            if (static_cast<int>(result.candidates.size()) >= maxLinked) {
                break;
            }
        }
    }
    result.diagnostics = {{QStringLiteral("seeds"), seedFiles.size()}, {QStringLiteral("linked"), hops}};
    return result;
}

Retrieval libraryEvidence(CoreDatabase &database, const QString &libraryId, const QString &query, int limit, bool setAsideHistorical)
{
    Retrieval result;

    if (libraryId.isEmpty()) {
        return result;
    }

    const auto library = LibraryRepository::libraryById(database, libraryId);

    if (!library || !library->value(QStringLiteral("archivedAt")).isNull()) {
        result.warnings.append(QStringLiteral("Automatic Library retrieval was skipped because this Chat's Library is unavailable."));
        return result;
    }

    const QString libraryName = library->value(QStringLiteral("name")).toString();
    LibraryRetrieval::SearchOptions options;
    options.setAsideHistorical = setAsideHistorical;
    const QVariantMap search = LibraryRetrieval::search(database, query, libraryId, limit, options);
    static const QSet<QString> benignWarnings{
        QStringLiteral("No indexed Library text matched the search query."),
        QStringLiteral("The query did not contain any searchable terms."),
    };

    for (const QVariant &warning : search.value(QStringLiteral("warnings")).toList()) {
        if (!benignWarnings.contains(warning.toString())) {
            result.warnings.append(warning.toString());
        }
    }

    for (const QVariant &value : search.value(QStringLiteral("candidates")).toList() + search.value(QStringLiteral("setAside")).toList()) {
        const QVariantMap candidate = value.toMap();
        SearchCandidate item;
        item.kind = Kind::LibraryEvidence;
        item.content = candidate.value(QStringLiteral("content")).toString();
        item.score = candidate.value(QStringLiteral("score")).toDouble();
        item.reason = candidate.value(QStringLiteral("reason")).toString();
        item.ref.sourceType = QStringLiteral("library-chunk");
        item.ref.sourceId = candidate.value(QStringLiteral("id")).toString();
        item.ref.libraryId = metadataString(candidate, "libraryId");
        item.ref.libraryName = libraryName;
        item.ref.fileId = metadataString(candidate, "fileId");
        item.ref.relativePath = metadataString(candidate, "relativePath");
        item.ref.startLine = metadataInt(candidate, "startLine");
        item.ref.endLine = metadataInt(candidate, "endLine");
        item.ref.producer = LibraryRetrieval::toolId;

        if (item.ref.libraryId.isEmpty()) {
            item.ref.libraryId = libraryId;
        }

        const QString setAsideReason = candidate.value(QStringLiteral("setAsideReason")).toString();
        if (!setAsideReason.isEmpty()) {
            item.ref.attributes.insert(QStringLiteral("document-status"), setAsideReason);
            result.setAside.append({item, setAsideReason});
            continue;
        }
        result.candidates.append(item);
    }

    return result;
}

Retrieval hybridLibraryEvidence(
    CoreDatabase &database,
    const QString &libraryId,
    const QString &query,
    const QVector<float> &queryVector,
    const ::Retrieval::HybridPolicy &policy,
    int limit
)
{
    Retrieval result;

    if (libraryId.isEmpty()) {
        return result;
    }

    const auto library = LibraryRepository::libraryById(database, libraryId);

    if (!library || !library->value(QStringLiteral("archivedAt")).isNull()) {
        result.warnings.append(QStringLiteral("Automatic Library retrieval was skipped because this Chat's Library is unavailable."));
        return result;
    }

    const QString libraryName = library->value(QStringLiteral("name")).toString();
    const ::Retrieval::HybridResult search = ::Retrieval::searchLibrary(database, libraryId, query, queryVector, policy, limit);
    static const QSet<QString> benignWarnings{
        QStringLiteral("No indexed Library text matched the search query."),
        QStringLiteral("The query did not contain any searchable terms."),
    };

    for (const QString &warning : search.warnings) {
        if (!benignWarnings.contains(warning)) {
            result.warnings.append(warning);
        }
    }

    const bool hybrid = search.diagnostics.value(QStringLiteral("mode")).toString() == QStringLiteral("hybrid");

    for (const ::Retrieval::HybridHit &hit : search.hits) {
        SearchCandidate item;
        item.kind = Kind::LibraryEvidence;
        item.content = hit.content;
        item.score = hit.score;
        item.reason = hit.reason;
        item.ref.sourceType = QStringLiteral("library-chunk");
        item.ref.sourceId = hit.chunkId;
        item.ref.libraryId = hit.libraryId.isEmpty() ? libraryId : hit.libraryId;
        item.ref.libraryName = libraryName;
        item.ref.fileId = hit.fileId;
        item.ref.relativePath = hit.relativePath;
        item.ref.startLine = hit.startLine;
        item.ref.endLine = hit.endLine;
        // Who found it, so the Inspector can tell keyword from semantic hits.
        item.ref.producer = !hybrid                ? LibraryRetrieval::toolId
            : hit.lexicalRank > 0 && hit.semanticRank > 0 ? QStringLiteral("library-hybrid")
            : hit.semanticRank > 0                        ? QStringLiteral("library-semantic")
                                                          : LibraryRetrieval::toolId;
        result.candidates.append(item);
    }

    result.diagnostics = search.diagnostics;
    result.diagnostics.insert(QStringLiteral("policy"), policy.toVariant());
    return result;
}

Retrieval wikiKnowledge(
    CoreDatabase &database,
    const QString &libraryId,
    const QString &query,
    const QVector<float> &queryVector,
    const ::Retrieval::HybridPolicy &policy,
    int limit
)
{
    Retrieval result;

    if (libraryId.isEmpty() || !KnowledgeRetrieval::hasKnowledge(database, libraryId)) {
        return result;
    }

    const auto library = LibraryRepository::libraryById(database, libraryId);

    if (!library || !library->value(QStringLiteral("archivedAt")).isNull()) {
        return result;
    }

    const QString libraryName = library->value(QStringLiteral("name")).toString();
    KnowledgeRetrieval::Result search = KnowledgeRetrieval::search(database, libraryId, query, queryVector, limit, policy);
    // Along typed relations, at most two steps: what a hit depends on, what
    // replaced it, what contradicts it (KNOWLEDGE.md, "Aliases and relations").
    KnowledgeRetrieval::addRelated(database, libraryId, search, 3);
    const bool hybrid = search.diagnostics.value(QStringLiteral("mode")).toString() == QStringLiteral("hybrid");

    for (const KnowledgeRetrieval::Hit &hit : search.hits) {
        SearchCandidate item;
        item.kind = Kind::WikiKnowledge;
        item.content = KnowledgeRetrieval::contextText(hit);
        item.score = hit.score;
        item.reason = hit.reason;
        item.ref.sourceType = hit.entryType == QStringLiteral("claim") ? QStringLiteral("wiki-claim") : QStringLiteral("wiki-page");
        item.ref.sourceId = hit.entryId;
        item.ref.libraryId = hit.libraryId;
        item.ref.libraryName = libraryName;
        // The virtual Wiki path: no file id, so it never counts against (or
        // is covered by) a real Library file.
        item.ref.relativePath = QStringLiteral("Wiki/%1.md").arg(hit.pageSlug);
        item.ref.producer = hit.foundBy == QStringLiteral("alias") ? QStringLiteral("wiki-alias")
            : !hit.foundBy.isEmpty()                          ? QStringLiteral("wiki-linked")
            : !hybrid                                         ? QStringLiteral("wiki-fts")
            : hit.lexicalRank > 0 && hit.semanticRank > 0     ? QStringLiteral("wiki-hybrid")
            : hit.semanticRank > 0                            ? QStringLiteral("wiki-semantic")
                                                              : QStringLiteral("wiki-fts");
        item.ref.createdAt = hit.updatedAt;
        item.ref.attributes = {
            {QStringLiteral("claim-type"), hit.claimType},
            {QStringLiteral("status"), hit.verificationStatus},
            {QStringLiteral("confidence"), QString::number(hit.confidence, 'f', 2)},
            {QStringLiteral("freshness"), hit.reviewStatus == QStringLiteral("needs-review") ? QStringLiteral("needs-review") : QStringLiteral("current")},
            {QStringLiteral("original-sources"), hit.sourceLabels.join(QStringLiteral("; "))},
            {QStringLiteral("pageId"), hit.pageId},
            {QStringLiteral("reconciledAt"), hit.reconciledAt},
        };
        if (hit.superseded) {
            item.ref.attributes.insert(QStringLiteral("document-status"), QStringLiteral("superseded"));
        }
        if (!hit.foundBy.isEmpty()) {
            item.ref.attributes.insert(QStringLiteral("found-by"), hit.foundBy);
        }
        if (!hit.relationOrigin.isEmpty()) {
            // Wording and provenance of the link, e.g. "implements (authored)".
            item.ref.attributes.insert(QStringLiteral("relation"),
                                       (hit.relationPredicate.isEmpty() ? hit.foundBy : hit.relationPredicate) + QStringLiteral(" (") + hit.relationOrigin + QLatin1Char(')'));
        }
        result.candidates.append(item);
    }

    result.diagnostics = search.diagnostics;
    return result;
}

Retrieval conversationRecall(CoreDatabase &database, const QString &query, const QString &chatId, int limit, bool acrossAgentChats, const QString &agentId, const QString &hatId)
{
    return conversationRecall(database, query, limit, Memory::Reader{agentId, hatId, QString(), chatId}, acrossAgentChats, false);
}

Retrieval conversationRecall(CoreDatabase &database, const QString &query, int limit, const Memory::Reader &reader, bool acrossChats, bool history)
{
    Retrieval result;
    const QStringList terms = ContextCompilers::distinctiveSearchTerms(query, 3);

    if (terms.isEmpty()) {
        return result;
    }

    const QVariantMap search = ContextCompilers::searchChatMessages(database, terms.join(QLatin1Char(' ')), limit, reader, acrossChats, history);

    for (const QVariant &value : search.value(QStringLiteral("candidates")).toList()) {
        const QVariantMap candidate = value.toMap();
        SearchCandidate item;
        item.kind = Kind::ConversationRecall;
        item.content = candidate.value(QStringLiteral("content")).toString();
        item.score = candidate.value(QStringLiteral("score")).toDouble();
        item.reason = candidate.value(QStringLiteral("reason")).toString();
        item.originalRole = metadataString(candidate, "role");
        item.ref.sourceType = QStringLiteral("chat-message");
        item.ref.sourceId = metadataString(candidate, "messageId");
        item.ref.chatId = metadataString(candidate, "chatId");
        item.ref.createdAt = metadataString(candidate, "createdAt");
        item.ref.producer = QStringLiteral("chat-message-fts");

        if (!item.ref.sourceId.isEmpty()) {
            result.candidates.append(item);
        }
    }

    return result;
}

bool deviceOnly(Kind kind, const QString &content, const QVariantMap &attributes)
{
    if (attributes.value(QStringLiteral("device-only")).toBool()) {
        return true;
    }
    if (kind == Kind::Memory) {
        return !Memory::Admission::mayLeaveDevice(content, QString());
    }
    if (kind == Kind::ConversationRecall) {
        return !Memory::Admission::mayLeaveDevice(content, QString());
    }
    return false;
}

int keepForDestination(QList<SearchCandidate> &candidates, bool external)
{
    if (!external) {
        return 0;
    }
    const qsizetype before = candidates.size();
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                    [](const SearchCandidate &candidate) { return deviceOnly(candidate.kind, candidate.content, candidate.ref.attributes); }),
                     candidates.end());
    return static_cast<int>(before - candidates.size());
}

namespace
{
QList<SearchCandidate> memoryCandidates(const QList<Memory::Hit> &hits, const QString &producer)
{
    QList<SearchCandidate> candidates;
    for (const Memory::Hit &hit : hits) {
        SearchCandidate item;
        item.kind = Kind::Memory;
        item.content = Memory::render(hit);
        item.score = hit.score;
        item.reason = hit.reason;
        item.ref.sourceType = QStringLiteral("memory");
        item.ref.sourceId = hit.memory.value(QStringLiteral("id")).toString();
        // Only a Library's own memories are bound to it (and so to the
        // request's AccessScope); an Agent's memories follow the Agent, like
        // its conversations.
        if (hit.memory.value(QStringLiteral("scope")).toString() == Memory::Scope::library) {
            item.ref.libraryId = hit.memory.value(QStringLiteral("libraryId")).toString();
        }
        item.ref.createdAt = hit.memory.value(QStringLiteral("validFrom")).toString();
        // The messages it was formed from, so the runtime can leave out a
        // memory whose source is already in the conversation it sends.
        QStringList messageIds;
        QSet<QString> chats;
        for (const QVariant &value : hit.memory.value(QStringLiteral("sources")).toList()) {
            const QVariantMap source = value.toMap();
            if (!source.value(QStringLiteral("chatId")).toString().isEmpty()) {
                chats.insert(source.value(QStringLiteral("chatId")).toString());
            }
            if (source.value(QStringLiteral("type")).toString() == QStringLiteral("chat-message")) {
                messageIds.append(source.value(QStringLiteral("messageId")).toString());
            }
        }
        if (chats.size() == 1) {
            item.ref.chatId = *chats.cbegin();
        }
        item.ref.producer = producer;
        item.ref.attributes = {
            {QStringLiteral("memory-kind"), hit.memory.value(QStringLiteral("kind"))},
            {QStringLiteral("origin"), hit.memory.value(QStringLiteral("origin"))},
            {QStringLiteral("scope"), hit.memory.value(QStringLiteral("scope"))},
            {QStringLiteral("status"), hit.historical ? QStringLiteral("superseded") : QStringLiteral("current")},
            {QStringLiteral("review"), hit.memory.value(QStringLiteral("reviewStatus"))},
            {QStringLiteral("valid-from"), hit.memory.value(QStringLiteral("validFrom")).toString().left(10)},
            {QStringLiteral("valid-until"), hit.memory.value(QStringLiteral("validUntil")).toString().left(10)},
            {QStringLiteral("source-messages"), messageIds},
        };
        // What the person wasn't sure of, or what is true only in a story,
        // must not read as a plain fact.
        const QString statement = hit.memory.value(QStringLiteral("statementType")).toString();
        if (statement == Memory::StatementType::assumption || statement == Memory::StatementType::fiction) {
            item.ref.attributes.insert(QStringLiteral("statement"), statement);
        }
        // Personal, or text the rules keep on the device (the replacement
        // quoted for a historical result counts too).
        if (!Memory::Admission::mayLeaveDevice(item.content, hit.memory.value(QStringLiteral("sensitivity")).toString())) {
            item.ref.attributes.insert(QStringLiteral("device-only"), true);
        }
        candidates.append(item);
    }
    return candidates;
}
}

Retrieval memories(CoreDatabase &database, const QString &query, const Memory::Reader &reader, const Memory::SearchPolicy &policy, const QVector<float> &queryVector)
{
    Retrieval result;
    const Memory::SearchResult search = Memory::search(database, query, reader, policy, queryVector);
    result.candidates = memoryCandidates(search.hits, queryVector.isEmpty() ? QStringLiteral("memory-fts") : QStringLiteral("memory-hybrid"));
    result.diagnostics = search.diagnostics;
    return result;
}

Retrieval conversationMemories(CoreDatabase &database, const QStringList &omittedMessageIds, const QStringList &includedMessageIds, const Memory::Reader &reader, int limit)
{
    Retrieval result;
    result.candidates = memoryCandidates(Memory::formedFrom(database, omittedMessageIds, includedMessageIds, reader, limit), QStringLiteral("memory-compaction"));
    return result;
}

Retrieval conversationDigest(const QString &chatId, const QList<StoredMessage> &omitted, const QSet<QString> &coveredMessageIds, int maxLines)
{
    Retrieval result;
    QStringList lines;
    QStringList sources;
    int replies = 0;
    int covered = 0;
    QString first;
    QString last;
    for (const StoredMessage &message : omitted) {
        if (message.role == QStringLiteral("assistant")) {
            ++replies;
            continue;
        }
        if (message.role != QStringLiteral("user")) {
            continue;
        }
        if (coveredMessageIds.contains(message.id)) {
            ++covered;
            continue;
        }
        const QString safe = Memory::Admission::redacted(message.content).simplified();
        if (safe.isEmpty()) {
            continue;
        }
        const QString date = message.createdAt.left(10);
        first = first.isEmpty() ? date : first;
        last = date;
        const bool question = safe.endsWith(QLatin1Char('?')) || safe.contains(QStringLiteral("? "));
        QString text = safe.left(160);
        if (safe.size() > 160) {
            const qsizetype cut = text.lastIndexOf(QLatin1Char(' '));
            text = text.left(cut > 80 ? cut : 160) + QStringLiteral("…");
        }
        lines.append(QStringLiteral("- %1 %2: %3 (message %4)").arg(date, question ? QStringLiteral("asked") : QStringLiteral("said"), text, message.id));
        sources.append(message.id);
    }
    if (lines.isEmpty()) {
        return result;
    }
    // The newest lines matter most when there are too many.
    if (lines.size() > maxLines) {
        const qsizetype dropped = lines.size() - maxLines;
        lines = lines.mid(dropped);
        sources = sources.mid(dropped);
        lines.prepend(QStringLiteral("- (%1 earlier messages not listed)").arg(dropped));
    }
    const QString header = QStringLiteral("Earlier in this conversation, before the messages shown (%1 to %2), the person wrote:").arg(first, last);
    QString footer;
    if (replies > 0 || covered > 0) {
        footer = QStringLiteral("\n(%1 assistant replies in that stretch are not repeated here%2.)")
                     .arg(replies)
                     .arg(covered > 0 ? QStringLiteral("; %1 messages are summed up by remembered notes").arg(covered) : QString());
    }
    SearchCandidate candidate;
    candidate.kind = Context::Kind::ConversationRecall;
    candidate.content = header + QLatin1Char('\n') + lines.join(QLatin1Char('\n')) + footer;
    candidate.score = 1.0;
    candidate.reason = QStringLiteral("older messages that did not fit, line by line from the originals");
    candidate.ref.sourceType = QStringLiteral("conversation-digest");
    candidate.ref.sourceId = chatId + QLatin1Char(':') + sources.first() + QLatin1Char('-') + sources.last();
    candidate.ref.chatId = chatId;
    candidate.ref.producer = QStringLiteral("compaction-digest");
    candidate.ref.attributes.insert(QStringLiteral("source-messages"), sources);
    result.candidates.append(candidate);
    return result;
}
}
