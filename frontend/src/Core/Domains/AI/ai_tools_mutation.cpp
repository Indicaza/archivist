// Library edit proposal tools: create_file, patch_file, create_directory,
// rename_file and move_file. They snapshot the Library state and record a
// reviewable AIEditProposals proposal; none of them writes to the Library.
#include "ai_tools_definition.h"
#include "ai_tools_input.h"
#include "ai_tools_read.h"

#include "Core/Domains/Libraries/library_edit_inspection.h"
#include "Core/Domains/Libraries/library_files.h"
#include "edit_file_system.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"
#include "edit_proposals.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUuid>
#include <QRegularExpression>
#include <QSet>

#include <limits>

using namespace AITools::Input;
using AITools::Context;
using AITools::ToolError;
using AITools::ReadTools::requireLibraryId;
using AITools::ReadTools::throwIfCancelled;

namespace
{
QString sha256Hex(const QString &text)
{
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QVariantMap proposeAndAnnounce(
    Context &context,
    const QString &summary,
    const QVariantMap &draft,
    const QString &failureMessage,
    const QString &expectedHash = {}
)
{
    const QVariantMap proposal = AIEditProposals::propose(*context.database, context.runId, summary, {draft});
    const QVariantList operations = proposal.value(QStringLiteral("operations")).toList();

    if (operations.isEmpty()) {
        throw CoreError(failureMessage);
    }

    const QVariantMap operation = operations.last().toMap();
    QVariantList types;

    for (const QVariant &item : operations) {
        types.append(item.toMap().value(QStringLiteral("type")));
    }

    QVariantMap payload{
        {QStringLiteral("proposalId"), proposal.value(QStringLiteral("id"))},
        {QStringLiteral("executionId"), context.executionId},
        {QStringLiteral("operationId"), operation.value(QStringLiteral("id"))},
        {QStringLiteral("operationCount"), operations.size()},
        {QStringLiteral("operationTypes"), types},
        {QStringLiteral("affectedPaths"), CoreValues::toVariantList(AIEditProposals::affectedPaths(operations))},
        {QStringLiteral("writesPerformed"), false},
    };

    if (!expectedHash.isEmpty()) {
        payload.insert(QStringLiteral("expectedHash"), expectedHash);
    }

    QVariantMap result{
        {QStringLiteral("proposalId"), proposal.value(QStringLiteral("id"))},
        {QStringLiteral("operationId"), operation.value(QStringLiteral("id"))},
    };

    if (context.emitEvent) {
        // Emitted after the caller builds its output, like the Node tools.
        result.insert(QStringLiteral("__payload"), payload);
    }

    return result;
}

QVariantMap finishProposal(Context &context, QVariantMap proposed, QVariantMap output)
{
    const QVariantMap payload = proposed.take(QStringLiteral("__payload")).toMap();
    output.insert(QStringLiteral("proposalId"), proposed.value(QStringLiteral("proposalId")));
    output.insert(QStringLiteral("operationId"), proposed.value(QStringLiteral("operationId")));
    output.insert(QStringLiteral("status"), QStringLiteral("proposed"));
    output.insert(QStringLiteral("writesPerformed"), false);

    if (context.emitEvent) {
        context.emitEvent(QStringLiteral("edit.proposed"), payload);
    }

    return output;
}

// Autonomous mode (AI_TOOLS.md "Execution modes"): in a worktree Archivist
// made for this task's work, an edit is written at once instead of
// proposed. The same checks as a proposal's apply: inside the Library, no
// links, the file unchanged since it was read (expectedHash), one atomic
// replace. Never set for a chat or for a person's own checkout.
QVariantMap writeInWorktree(Context &context, const QString &relativePath, const QString &expectedHash, const QString &content, const QVariantMap &extra)
{
    const QString libraryId = requireLibraryId(context);
    const QString root = LibraryEditInspection::canonicalLibraryRoot(*context.database, libraryId);
    const QString path = QDir(root).filePath(relativePath);
    if (!LibraryEditInspection::isInsideRoot(root, path)) {
        throw ToolError(QStringLiteral("permission_denied"), QStringLiteral("%1 is outside the worktree.").arg(relativePath));
    }
    QString beforeHash;
    if (expectedHash.isEmpty()) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        EditFileSystem::writeExclusive(path, content);
    } else {
        QFile current(path);
        if (!current.open(QIODevice::ReadOnly)) {
            throw ToolError(QStringLiteral("execution_failed"), QStringLiteral("%1 can't be read now.").arg(relativePath));
        }
        beforeHash = QString::fromLatin1(QCryptographicHash::hash(current.readAll(), QCryptographicHash::Sha256).toHex());
        current.close();
        if (beforeHash != expectedHash) {
            throw ToolError(QStringLiteral("stale"), QStringLiteral("%1 changed after it was read; nothing was written.").arg(relativePath),
                            {{QStringLiteral("hint"), QStringLiteral("Read the lines again and repeat the edit.")}});
        }
        const QString temporary = QDir(QFileInfo(path).absolutePath())
                                      .filePath(QStringLiteral(".%1.archivist-%2.tmp").arg(QFileInfo(path).fileName(), QUuid::createUuid().toString(QUuid::Id128).left(8)));
        EditFileSystem::writeExclusive(temporary, content);
        try {
            EditFileSystem::rename(temporary, path);
        } catch (...) {
            QFile::remove(temporary);
            throw;
        }
    }
    // Reads and search see the change at once.
    try {
        LibraryFiles::scan(*context.database, libraryId);
    } catch (const std::exception &) {
        // The file is written; the catalog catches up on its next scan.
    }
    QVariantMap result = extra;
    result.insert(QStringLiteral("applied"), true);
    result.insert(QStringLiteral("writesPerformed"), true);
    result.insert(QStringLiteral("isolatedWorktree"), true);
    result.insert(QStringLiteral("relativePath"), relativePath);
    if (!beforeHash.isEmpty()) {
        result.insert(QStringLiteral("beforeHash"), beforeHash);
    }
    result.insert(QStringLiteral("afterHash"), sha256Hex(content));
    return result;
}

QVariantMap createFileTool(const QVariantMap &input, Context &context)
{
    throwIfCancelled(context);
    const QString libraryId = requireLibraryId(context);
    const auto target = LibraryEditInspection::createTarget(*context.database, libraryId, input.value(QStringLiteral("path")).toString(), {},
                                                             AIEditProposals::plannedDirectories(*context.database, context.runId));
    throwIfCancelled(context);
    const QString content = input.value(QStringLiteral("content")).toString();
    if (context.isolatedWorktree) {
        return writeInWorktree(context, target.relativePath, {}, content, {{QStringLiteral("operationType"), QStringLiteral("create_file")}});
    }
    const QVariantMap proposed = proposeAndAnnounce(
        context,
        QStringLiteral("Create %1").arg(target.relativePath),
        {{QStringLiteral("type"), QStringLiteral("create_file")}, {QStringLiteral("destinationPath"), target.relativePath}, {QStringLiteral("afterContent"), content}},
        QStringLiteral("The create-file proposal did not retain its operation.")
    );

    return finishProposal(context, proposed, {
        {QStringLiteral("operationType"), QStringLiteral("create_file")},
        {QStringLiteral("relativePath"), target.relativePath},
        {QStringLiteral("expectedState"), target.expectedState},
        {QStringLiteral("contentSha256"), sha256Hex(content)},
    });
}

QVariantMap patchFileTool(const QVariantMap &input, Context &context)
{
    throwIfCancelled(context);
    const QString libraryId = requireLibraryId(context);
    const auto source = LibraryEditInspection::textFile(*context.database, libraryId, input.value(QStringLiteral("path")).toString());
    throwIfCancelled(context);
    const QString content = input.value(QStringLiteral("content")).toString();

    if (source.content == content) {
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("patch_file requires proposed content to differ from the current file."));
    }
    if (context.isolatedWorktree) {
        return writeInWorktree(context, source.relativePath, source.sha256, content, {{QStringLiteral("operationType"), QStringLiteral("patch_file")}});
    }

    const QVariantMap proposed = proposeAndAnnounce(
        context,
        QStringLiteral("Patch %1").arg(source.relativePath),
        {
            {QStringLiteral("type"), QStringLiteral("patch_file")},
            {QStringLiteral("sourcePath"), source.relativePath},
            {QStringLiteral("expectedHash"), source.sha256},
            {QStringLiteral("beforeContent"), source.content},
            {QStringLiteral("afterContent"), content},
        },
        QStringLiteral("The patch-file proposal did not retain its operation."),
        source.sha256
    );

    return finishProposal(context, proposed, {
        {QStringLiteral("operationType"), QStringLiteral("patch_file")},
        {QStringLiteral("relativePath"), source.relativePath},
        {QStringLiteral("expectedHash"), source.sha256},
        {QStringLiteral("proposedContentSha256"), sha256Hex(content)},
        {QStringLiteral("beforeSizeBytes"), source.sizeBytes},
        {QStringLiteral("afterSizeBytes"), content.toUtf8().size()},
        {QStringLiteral("sourceModifiedAt"), source.modifiedAt},
    });
}

// ---- edit_file: targeted replacements, proposed as one patch_file ----

// Line number (1-based) of character offset `at`.
int lineAt(const QString &text, qsizetype at)
{
    return int(QStringView(text).left(at).count(QLatin1Char('\n'))) + 1;
}

// Lines that look like the first line of `oldText`, for an edit that
// matched nothing: shared words, best first. The model fixes its text from
// these instead of reading the whole file again.
QVariantList closestLines(const QString &content, const QString &oldText)
{
    QString probe;
    for (const QString &line : oldText.split(QLatin1Char('\n'))) {
        if (!line.trimmed().isEmpty()) {
            probe = line.trimmed();
            break;
        }
    }
    static const QRegularExpression word(QStringLiteral("\\w+"));
    QSet<QString> wanted;
    for (auto it = word.globalMatch(probe.toLower()); it.hasNext();) {
        wanted.insert(it.next().captured(0));
    }
    if (wanted.isEmpty()) {
        return {};
    }
    struct Candidate
    {
        double score;
        int line;
        QString text;
    };
    QList<Candidate> candidates;
    const QStringList lines = content.split(QLatin1Char('\n'));
    for (int index = 0; index < lines.size(); ++index) {
        QSet<QString> have;
        for (auto it = word.globalMatch(lines.at(index).toLower()); it.hasNext();) {
            have.insert(it.next().captured(0));
        }
        const qsizetype shared = QSet<QString>(have).intersect(wanted).size();
        if (shared == 0) {
            continue;
        }
        candidates.append({double(shared) / double(wanted.size() + have.size() - shared), index + 1, lines.at(index)});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) { return a.score > b.score; });
    QVariantList result;
    for (const Candidate &candidate : candidates.mid(0, 3)) {
        result.append(QVariantMap{{QStringLiteral("line"), candidate.line}, {QStringLiteral("text"), candidate.text.left(300)}});
    }
    return result;
}

QVariantMap parseEditFile(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("path"), QStringLiteral("edits")});
    const QVariant edits = map.value(QStringLiteral("edits"));
    if (edits.typeId() != QMetaType::QVariantList) {
        invalid(QStringLiteral("edits"), QStringLiteral("Expected array."));
    }
    const QVariantList items = edits.toList();
    if (items.isEmpty() || items.size() > 20) {
        invalid(QStringLiteral("edits"), QStringLiteral("Give 1 to 20 edits."));
    }
    QVariantList parsed;
    for (int index = 0; index < items.size(); ++index) {
        const QString path = QStringLiteral("edits[%1]").arg(index);
        if (items.at(index).typeId() != QMetaType::QVariantMap) {
            invalid(path, QStringLiteral("Expected an object with oldText and newText."));
        }
        const QVariantMap item = strictObject(items.at(index), {QStringLiteral("oldText"), QStringLiteral("newText")});
        const QVariant oldText = item.value(QStringLiteral("oldText"));
        const QVariant newText = item.value(QStringLiteral("newText"));
        if (oldText.typeId() != QMetaType::QString || oldText.toString().isEmpty()) {
            invalid(path + QStringLiteral(".oldText"), QStringLiteral("Expected the exact text to replace (not empty)."));
        }
        if (newText.typeId() != QMetaType::QString) {
            invalid(path + QStringLiteral(".newText"), QStringLiteral("Expected string (\"\" deletes)."));
        }
        parsed.append(QVariantMap{{QStringLiteral("oldText"), oldText}, {QStringLiteral("newText"), newText}});
    }
    return {
        {QStringLiteral("path"), stringField(map, QStringLiteral("path"), 1, 1024, true)},
        {QStringLiteral("edits"), parsed},
    };
}

QVariantMap editFileTool(const QVariantMap &input, Context &context)
{
    throwIfCancelled(context);
    const QString libraryId = requireLibraryId(context);
    const auto source = LibraryEditInspection::textFile(*context.database, libraryId, input.value(QStringLiteral("path")).toString());
    throwIfCancelled(context);
    // Match in the file's own line endings, so a CRLF file stays CRLF.
    const bool crlf = source.content.contains(QStringLiteral("\r\n"));
    const auto native = [crlf](QString text) {
        if (crlf) {
            text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
        }
        return text;
    };
    QString content = source.content;
    int firstLine = std::numeric_limits<int>::max();
    int lastLine = 0;
    const QVariantList edits = input.value(QStringLiteral("edits")).toList();
    for (int index = 0; index < edits.size(); ++index) {
        const QVariantMap edit = edits.at(index).toMap();
        const QString oldText = native(edit.value(QStringLiteral("oldText")).toString());
        const QString newText = native(edit.value(QStringLiteral("newText")).toString());
        const qsizetype at = content.indexOf(oldText);
        if (at < 0) {
            throw ToolError(QStringLiteral("invalid_input"),
                            QStringLiteral("Edit %1: oldText isn't in %2 (it must match exactly, spaces included).").arg(index).arg(source.relativePath),
                            {{QStringLiteral("editIndex"), index}, {QStringLiteral("reason"), QStringLiteral("not_found")},
                             {QStringLiteral("closestLines"), closestLines(content, oldText)},
                             {QStringLiteral("hint"), QStringLiteral("Copy the text from read_file_range for those lines, then try again. No edit was made.")}});
        }
        const qsizetype again = content.indexOf(oldText, at + 1);
        if (again >= 0) {
            QVariantList lines;
            for (qsizetype found = at; found >= 0 && lines.size() < 10; found = content.indexOf(oldText, found + 1)) {
                lines.append(lineAt(content, found));
            }
            throw ToolError(QStringLiteral("invalid_input"),
                            QStringLiteral("Edit %1: oldText appears more than once in %2.").arg(index).arg(source.relativePath),
                            {{QStringLiteral("editIndex"), index}, {QStringLiteral("reason"), QStringLiteral("ambiguous")}, {QStringLiteral("lines"), lines},
                             {QStringLiteral("hint"), QStringLiteral("Add a neighbouring line to oldText so it matches once. No edit was made.")}});
        }
        firstLine = std::min(firstLine, lineAt(content, at));
        content.replace(at, oldText.size(), newText);
        lastLine = std::max(lastLine, lineAt(content, at + newText.size()));
    }
    if (content == source.content) {
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("These edits leave %1 unchanged.").arg(source.relativePath));
    }
    if (context.isolatedWorktree) {
        return writeInWorktree(context, source.relativePath, source.sha256, content, {
            {QStringLiteral("operationType"), QStringLiteral("edit_file")},
            {QStringLiteral("replacements"), edits.size()},
            {QStringLiteral("changedLines"), QVariantMap{{QStringLiteral("from"), firstLine}, {QStringLiteral("to"), lastLine}}},
        });
    }

    const QVariantMap proposed = proposeAndAnnounce(
        context,
        QStringLiteral("Edit %1").arg(source.relativePath),
        {
            {QStringLiteral("type"), QStringLiteral("patch_file")},
            {QStringLiteral("sourcePath"), source.relativePath},
            {QStringLiteral("expectedHash"), source.sha256},
            {QStringLiteral("beforeContent"), source.content},
            {QStringLiteral("afterContent"), content},
        },
        QStringLiteral("The edit proposal did not retain its operation."),
        source.sha256
    );
    return finishProposal(context, proposed, {
        {QStringLiteral("operationType"), QStringLiteral("patch_file")},
        {QStringLiteral("relativePath"), source.relativePath},
        {QStringLiteral("expectedHash"), source.sha256},
        {QStringLiteral("proposedContentSha256"), sha256Hex(content)},
        {QStringLiteral("replacements"), edits.size()},
        {QStringLiteral("changedLines"), QVariantMap{{QStringLiteral("from"), firstLine}, {QStringLiteral("to"), lastLine}}},
        {QStringLiteral("beforeSizeBytes"), source.sizeBytes},
        {QStringLiteral("afterSizeBytes"), content.toUtf8().size()},
    });
}

QVariantMap createDirectoryTool(const QVariantMap &input, Context &context)
{
    throwIfCancelled(context);
    const QString libraryId = requireLibraryId(context);
    const auto target =
        LibraryEditInspection::directoryCreateTarget(*context.database, libraryId, input.value(QStringLiteral("path")).toString(),
                                                     AIEditProposals::plannedDirectories(*context.database, context.runId));
    throwIfCancelled(context);
    const QVariantMap proposed = proposeAndAnnounce(
        context,
        QStringLiteral("Create directory %1").arg(target.relativePath),
        {{QStringLiteral("type"), QStringLiteral("create_directory")}, {QStringLiteral("destinationPath"), target.relativePath}},
        QStringLiteral("The create-directory proposal did not retain its operation.")
    );

    return finishProposal(context, proposed, {
        {QStringLiteral("operationType"), QStringLiteral("create_directory")},
        {QStringLiteral("relativePath"), target.relativePath},
        {QStringLiteral("expectedState"), target.expectedState},
    });
}

QVariantMap relocateTool(const QVariantMap &input, Context &context, const QString &type)
{
    throwIfCancelled(context);
    const QString libraryId = requireLibraryId(context);
    const auto source = LibraryEditInspection::textFile(*context.database, libraryId, input.value(QStringLiteral("sourcePath")).toString());
    const auto destination =
        LibraryEditInspection::createTarget(*context.database, libraryId, input.value(QStringLiteral("destinationPath")).toString(), source.relativePath,
                                            AIEditProposals::plannedDirectories(*context.database, context.runId));
    throwIfCancelled(context);
    const bool rename = type == QStringLiteral("rename_file");
    const QVariantMap proposed = proposeAndAnnounce(
        context,
        QStringLiteral("%1 %2 to %3").arg(rename ? QStringLiteral("Rename") : QStringLiteral("Move"), source.relativePath, destination.relativePath),
        {
            {QStringLiteral("type"), type},
            {QStringLiteral("sourcePath"), source.relativePath},
            {QStringLiteral("destinationPath"), destination.relativePath},
            {QStringLiteral("expectedHash"), source.sha256},
        },
        rename ? QStringLiteral("The rename-file proposal did not retain its operation.")
               : QStringLiteral("The move-file proposal did not retain its operation."),
        source.sha256
    );

    return finishProposal(context, proposed, {
        {QStringLiteral("operationType"), type},
        {QStringLiteral("sourcePath"), source.relativePath},
        {QStringLiteral("destinationPath"), destination.relativePath},
        {QStringLiteral("expectedHash"), source.sha256},
        {QStringLiteral("sourceSizeBytes"), source.sizeBytes},
        {QStringLiteral("sourceModifiedAt"), source.modifiedAt},
    });
}

QVariantMap proposalOutputSummary(const QVariantMap &output, const QStringList &keys)
{
    QVariantMap summary = pick(output, keys);
    summary.insert(QStringLiteral("proposalId"), output.value(QStringLiteral("proposalId")));
    summary.insert(QStringLiteral("writesPerformed"), output.value(QStringLiteral("writesPerformed")));
    return summary;
}
} // namespace

namespace AITools
{
QList<Definition> libraryMutationTools()
{
    QList<Definition> tools;
    const QString mutation = safeLocalMutationPermission;
    const QString proposal = proposalMode;

    const auto pathAndContent = [](const QVariant &input) {
        const QVariantMap map = strictObject(input, {QStringLiteral("path"), QStringLiteral("content")});
        const QString path = stringField(map, QStringLiteral("path"), 1, 1024);
        return QVariantMap{
            {QStringLiteral("path"), path},
            {QStringLiteral("content"), stringField(map, QStringLiteral("content"), 0, std::numeric_limits<int>::max())},
        };
    };
    const auto pathAndContentSummary = [](const QVariantMap &input) {
        return QVariantMap{
            {QStringLiteral("relativePath"), input.value(QStringLiteral("path"))},
            {QStringLiteral("contentCharacterCount"), input.value(QStringLiteral("content")).toString().size()},
        };
    };
    const auto relocate = [](const QVariant &input) {
        const QVariantMap map = strictObject(input, {QStringLiteral("sourcePath"), QStringLiteral("destinationPath")});
        const QString source = stringField(map, QStringLiteral("sourcePath"), 1, 1024);
        return QVariantMap{
            {QStringLiteral("sourcePath"), source},
            {QStringLiteral("destinationPath"), stringField(map, QStringLiteral("destinationPath"), 1, 1024)},
        };
    };
    const auto relocateSummary = [](const QVariantMap &input) {
        return pick(input, {QStringLiteral("sourcePath"), QStringLiteral("destinationPath")});
    };

    tools.append({
        QStringLiteral("create_file"),
        QStringLiteral("Propose Library File Creation"),
        QStringLiteral("Create a reviewable proposal for a new UTF-8 text file in the active Library. This tool never writes the file; execution requires later user approval."),
        mutation, proposal,
        objectSchema(
            {
                {QStringLiteral("path"), stringSchema(1, 1024, QStringLiteral("Library-relative destination path for the proposed new file."))},
                {QStringLiteral("content"), stringSchema(0, 0, QStringLiteral("Complete UTF-8 text content proposed for the new file."))},
            },
            {QStringLiteral("path"), QStringLiteral("content")}
        ),
        pathAndContent,
        createFileTool,
        pathAndContentSummary,
        [](const QVariantMap &output) {
            return proposalOutputSummary(output, {QStringLiteral("relativePath"), QStringLiteral("expectedState")});
        },
    });

    tools.append({
        QStringLiteral("patch_file"),
        QStringLiteral("Propose Library File Patch"),
        QStringLiteral("Create a reviewable proposal to replace the complete UTF-8 text content of an existing Library file. Archivist snapshots the exact current content and SHA-256 first; this tool never writes the file."),
        mutation, proposal,
        objectSchema(
            {
                {QStringLiteral("path"), stringSchema(1, 1024, QStringLiteral("Library-relative path of the existing text file to change."))},
                {QStringLiteral("content"), stringSchema(0, 0, QStringLiteral("Complete replacement UTF-8 text content proposed for the file. Preserve any content that should remain unchanged."))},
            },
            {QStringLiteral("path"), QStringLiteral("content")}
        ),
        pathAndContent,
        patchFileTool,
        pathAndContentSummary,
        [](const QVariantMap &output) {
            return proposalOutputSummary(output, {QStringLiteral("relativePath"), QStringLiteral("expectedHash")});
        },
    });

    tools.append({
        QStringLiteral("edit_file"),
        QStringLiteral("Propose Library File Edit"),
        QStringLiteral("Propose targeted changes to an existing Library text file: each edit replaces oldText, which must appear exactly "
                       "once (copy it from read_file_range, spaces included), with newText (\"\" deletes). Edits apply in order. A missed or "
                       "ambiguous match changes nothing and says where to look. Archivist snapshots the file first; this tool never writes it."),
        mutation, proposal,
        objectSchema(
            {
                {QStringLiteral("path"), stringSchema(1, 1024, QStringLiteral("Library-relative path of the existing text file."))},
                {QStringLiteral("edits"), QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("array")},
                    {QStringLiteral("minItems"), 1},
                    {QStringLiteral("maxItems"), 20},
                    {QStringLiteral("items"), objectSchema({
                        {QStringLiteral("oldText"), stringSchema(1, 0, QStringLiteral("Exact current text, unique in the file."))},
                        {QStringLiteral("newText"), stringSchema(0, 0, QStringLiteral("Replacement text."))},
                    }, {QStringLiteral("oldText"), QStringLiteral("newText")})},
                }},
            },
            {QStringLiteral("path"), QStringLiteral("edits")}
        ),
        parseEditFile,
        editFileTool,
        [](const QVariantMap &input) {
            return QVariantMap{{QStringLiteral("path"), input.value(QStringLiteral("path"))}, {QStringLiteral("edits"), input.value(QStringLiteral("edits")).toList().size()}};
        },
        [](const QVariantMap &output) {
            return proposalOutputSummary(output, {QStringLiteral("relativePath"), QStringLiteral("expectedHash"), QStringLiteral("replacements")});
        },
    });

    tools.append({
        QStringLiteral("create_directory"),
        QStringLiteral("Propose Library Directory Creation"),
        QStringLiteral("Create a reviewable proposal for a new directory in the active Library. The parent directory must already exist. This tool never creates the directory; execution requires later user approval."),
        mutation, proposal,
        objectSchema(
            {{QStringLiteral("path"), stringSchema(1, 1024, QStringLiteral("Library-relative path for the proposed new directory. Its parent directory must already exist."))}},
            {QStringLiteral("path")}
        ),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, {QStringLiteral("path")});
            return QVariantMap{{QStringLiteral("path"), stringField(map, QStringLiteral("path"), 1, 1024)}};
        },
        createDirectoryTool,
        [](const QVariantMap &input) { return QVariantMap{{QStringLiteral("relativePath"), input.value(QStringLiteral("path"))}}; },
        [](const QVariantMap &output) {
            return proposalOutputSummary(output, {QStringLiteral("relativePath"), QStringLiteral("expectedState")});
        },
    });

    tools.append({
        QStringLiteral("rename_file"),
        QStringLiteral("Propose Library File Rename"),
        QStringLiteral("Create a reviewable proposal to rename an existing supported UTF-8 Library text file within its current directory. Archivist snapshots the exact current SHA-256 and requires the destination to be absent. This tool never renames the file."),
        mutation, proposal,
        objectSchema(
            {
                {QStringLiteral("sourcePath"), stringSchema(1, 1024, QStringLiteral("Library-relative path of the existing text file to rename."))},
                {QStringLiteral("destinationPath"), stringSchema(1, 1024, QStringLiteral("Library-relative destination path in the same directory, using the new file name."))},
            },
            {QStringLiteral("sourcePath"), QStringLiteral("destinationPath")}
        ),
        relocate,
        [](const QVariantMap &input, Context &context) { return relocateTool(input, context, QStringLiteral("rename_file")); },
        relocateSummary,
        [](const QVariantMap &output) {
            return proposalOutputSummary(output, {QStringLiteral("sourcePath"), QStringLiteral("destinationPath"), QStringLiteral("expectedHash")});
        },
    });

    tools.append({
        QStringLiteral("move_file"),
        QStringLiteral("Propose Library File Move"),
        QStringLiteral("Create a reviewable proposal to move an existing supported UTF-8 Library text file to another existing Library directory while preserving its file name. Archivist snapshots the exact current SHA-256 and requires the destination to be absent. This tool never moves the file."),
        mutation, proposal,
        objectSchema(
            {
                {QStringLiteral("sourcePath"), stringSchema(1, 1024, QStringLiteral("Library-relative path of the existing text file to move."))},
                {QStringLiteral("destinationPath"), stringSchema(1, 1024, QStringLiteral("Library-relative path in another existing directory. Preserve the source file name."))},
            },
            {QStringLiteral("sourcePath"), QStringLiteral("destinationPath")}
        ),
        relocate,
        [](const QVariantMap &input, Context &context) { return relocateTool(input, context, QStringLiteral("move_file")); },
        relocateSummary,
        [](const QVariantMap &output) {
            return proposalOutputSummary(output, {QStringLiteral("sourcePath"), QStringLiteral("destinationPath"), QStringLiteral("expectedHash")});
        },
    });

    AITools::applyTraits(tools, {
        {QStringLiteral("edit_file"), AITools::Traits{.family = QStringLiteral("edit"), .useWhen = QStringLiteral("Change a few lines of an existing file."), .avoidWhen = QStringLiteral("Creating a file: create_file. Rewriting most of a file: patch_file."), .example = QStringLiteral("{\"path\":\"config/network.yaml\",\"edits\":[{\"oldText\":\"retry: 3\",\"newText\":\"retry: 5\"}]}"), .sideEffects = QStringLiteral("proposal"), .idempotent = false, .core = true, .undo = QStringLiteral("Undo on the applied proposal")}},
        {QStringLiteral("create_file"), AITools::Traits{.family = QStringLiteral("edit"), .useWhen = QStringLiteral("Add a new text file."), .avoidWhen = QStringLiteral("The file already exists: change it with edit_file."), .example = QStringLiteral("{\"path\":\"docs/notes.md\",\"content\":\"# Notes\\n\"}"), .sideEffects = QStringLiteral("proposal"), .idempotent = false, .undo = QStringLiteral("Undo on the applied proposal")}},
        {QStringLiteral("patch_file"), AITools::Traits{.family = QStringLiteral("edit"), .useWhen = QStringLiteral("Rewrite a small file from top to bottom."), .avoidWhen = QStringLiteral("Changing a few lines: edit_file sends only the changed text."), .example = QStringLiteral("{\"path\":\"notes.txt\",\"content\":\"the complete new text\\n\"}"), .sideEffects = QStringLiteral("proposal"), .idempotent = false, .undo = QStringLiteral("Undo on the applied proposal")}},
        {QStringLiteral("create_directory"), AITools::Traits{.family = QStringLiteral("edit"), .useWhen = QStringLiteral("Add a new folder whose parent exists."), .avoidWhen = QStringLiteral("Creating a file creates nothing else: make the folder first."), .example = QStringLiteral("{\"path\":\"docs/guides\"}"), .sideEffects = QStringLiteral("proposal"), .idempotent = false, .undo = QStringLiteral("Undo on the applied proposal")}},
        {QStringLiteral("rename_file"), AITools::Traits{.family = QStringLiteral("edit"), .useWhen = QStringLiteral("Give a file a new name in the same folder."), .avoidWhen = QStringLiteral("Moving to another folder: move_file."), .example = QStringLiteral("{\"sourcePath\":\"notes.txt\",\"destinationPath\":\"notes-old.txt\"}"), .sideEffects = QStringLiteral("proposal"), .idempotent = false, .undo = QStringLiteral("Undo on the applied proposal")}},
        {QStringLiteral("move_file"), AITools::Traits{.family = QStringLiteral("edit"), .useWhen = QStringLiteral("Move a file to another existing folder, keeping its name."), .avoidWhen = QStringLiteral("Renaming in place: rename_file."), .example = QStringLiteral("{\"sourcePath\":\"notes.txt\",\"destinationPath\":\"archive/notes.txt\"}"), .sideEffects = QStringLiteral("proposal"), .idempotent = false, .undo = QStringLiteral("Undo on the applied proposal")}},
    });
    return tools;
}
} // namespace AITools
