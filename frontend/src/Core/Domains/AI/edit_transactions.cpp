#include "edit_transactions.h"

#include "Core/Domains/Libraries/library_edit_inspection.h"
#include "Core/Domains/Libraries/library_file_policy.h"
#include "Core/Domains/Libraries/library_file_repository.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Worktrees/workspace_change_journal.h"
#include "Core/Support/core_values.h"
#include "Core/Support/file_identity.h"
#include "Core/Support/js_compat.h"
#include "Core/core_error.h"
#include "edit_file_system.h"
#include "edit_proposals.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QSet>
#include <QUuid>
#include <QtDebug>
#include <algorithm>

using namespace CoreValues;
namespace Inspection = LibraryEditInspection;

namespace
{
using Rollback = std::function<void()>;

// AIEditProposalStaleError
struct StaleError
{
    QString message;
};

namespace Fs = EditFileSystem;
using FsError = EditFileSystem::Error;

void ignoreErrors(const std::function<void()> &work)
{
    try {
        work();
    } catch (...) {
    }
}

QString errorMessage(const std::exception &error)
{
    QString message;

    if (const auto *core = dynamic_cast<const CoreError *>(&error)) {
        message = core->message();
    } else if (const auto *fs = dynamic_cast<const FsError *>(&error)) {
        message = fs->message();
    } else {
        message = QString::fromUtf8(error.what());
    }

    return JsCompat::isBlank(message) ? QStringLiteral("An unknown AI edit transaction error occurred.") : message;
}

bool isStaleFilesystemError(const FsError &error)
{
    switch (error.kind()) {
    case Fs::Code::Exists:
    case Fs::Code::NotFound:
    case Fs::Code::NotDirectory:
    case Fs::Code::Loop:
    case Fs::Code::Access:
    case Fs::Code::Permission:
    case Fs::Code::NotEmpty:
        return true;
    default:
        return false;
    }
}

QString canonicalRoot(CoreDatabase &database, const QString &libraryId)
{
    try {
        return Inspection::canonicalLibraryRoot(database, libraryId);
    } catch (const CoreError &error) {
        if (error.message() == QStringLiteral("Archived Libraries cannot accept AI edit proposals.")) {
            throw CoreError(QStringLiteral("Archived Libraries cannot execute AI edit proposals."));
        }

        throw;
    }
}

QString absolutePath(const QString &rootPath, const QString &relativePath)
{
    const QString path = QDir::cleanPath(rootPath + QLatin1Char('/') + relativePath);

    if (!Inspection::isInsideRoot(rootPath, path)) {
        throw CoreError(QStringLiteral("The AI edit operation escaped the Library root."));
    }

    return path;
}

QString parentDirectory(const QString &path)
{
    return path.left(path.lastIndexOf(QLatin1Char('/')));
}

QString fileName(const QString &path)
{
    return path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
}

QString text(const QVariantMap &operation, const char *key)
{
    const QVariant value = operation.value(QLatin1String(key));
    return isNullish(value) ? QString() : value.toString();
}

bool hasText(const QVariantMap &operation, const char *key)
{
    return !isNullish(operation.value(QLatin1String(key)));
}

QString requireField(const QVariantMap &operation, const char *key, const QString &label)
{
    const QString value = text(operation, key);

    if (value.isEmpty() && (std::strcmp(key, "afterContent") != 0 && std::strcmp(key, "beforeContent") != 0)) {
        throw CoreError(QStringLiteral("AI edit operation %1 is missing its %2.").arg(operation.value(QStringLiteral("id")).toString(), label));
    }

    if (!hasText(operation, key)) {
        throw CoreError(QStringLiteral("AI edit operation %1 is missing its %2.").arg(operation.value(QStringLiteral("id")).toString(), label));
    }

    return value;
}

QString sourcePath(const QVariantMap &operation) { return requireField(operation, "sourcePath", QStringLiteral("source path")); }
QString destinationPath(const QVariantMap &operation) { return requireField(operation, "destinationPath", QStringLiteral("destination path")); }
QString expectedHash(const QVariantMap &operation) { return requireField(operation, "expectedHash", QStringLiteral("expected hash")); }
QString afterHash(const QVariantMap &operation) { return requireField(operation, "afterHash", QStringLiteral("final hash")); }
QString afterContent(const QVariantMap &operation) { return requireField(operation, "afterContent", QStringLiteral("proposed content")); }
QString beforeContent(const QVariantMap &operation) { return requireField(operation, "beforeContent", QStringLiteral("original content")); }

void requireWritablePath(const QString &path)
{
    if (!Fs::writable(path)) {
        throw CoreError(QStringLiteral("Archivist cannot write the approved edit source."));
    }
}

void requireWritableParent(const QString &path)
{
    if (!Fs::writable(parentDirectory(path))) {
        throw CoreError(QStringLiteral("Archivist cannot modify the approved edit source folder."));
    }
}

QVariantList operationsWithStatus(const QVariantMap &proposal, const QString &status, bool descending = false)
{
    QVariantList result;

    for (const QVariant &operation : proposal.value(QStringLiteral("operations")).toList()) {
        if (operation.toMap().value(QStringLiteral("status")).toString() == status) {
            result.append(operation);
        }
    }

    std::stable_sort(result.begin(), result.end(), [descending](const QVariant &left, const QVariant &right) {
        const int a = left.toMap().value(QStringLiteral("ordinal")).toInt();
        const int b = right.toMap().value(QStringLiteral("ordinal")).toInt();
        return descending ? a > b : a < b;
    });
    return result;
}

QVariantList ids(const QVariantList &operations)
{
    QVariantList result;

    for (const QVariant &operation : operations) {
        result.append(operation.toMap().value(QStringLiteral("id")));
    }

    return result;
}

QString hashFile(const QString &path)
{
    QFile file(path);

    if (!file.open(QIODevice::ReadOnly)) {
        throw FsError(Fs::Code::NotFound, QStringLiteral("open"), path);
    }

    return QString::fromLatin1(QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex());
}

// Runs an inspection and turns any failure into a StaleError.
template<typename Work>
void staleOnFailure(Work &&work)
{
    try {
        work();
    } catch (const StaleError &) {
        throw;
    } catch (const std::exception &error) {
        throw StaleError{errorMessage(error)};
    }
}

// A rename that only changes letter case on a case-insensitive volume:
// both names are the same file, so link() would fail with "exists".
bool isCaseOnlyRename(const QString &from, const QString &to)
{
    return from != to && from.compare(to, Qt::CaseInsensitive) == 0 && FileIdentity::sameFile(from, to);
}

// Renames through a temporary name, since some volumes ignore a rename
// between two spellings of one name. Puts the file back if the second step
// fails.
void renameCaseOnly(const QString &from, const QString &to)
{
    const QString temporary = QStringLiteral("%1/.archivist-case-%2").arg(parentDirectory(from), QUuid::createUuid().toString(QUuid::WithoutBraces));
    Fs::rename(from, temporary);

    try {
        Fs::rename(temporary, to);
    } catch (...) {
        ignoreErrors([&]() { Fs::rename(temporary, from); });
        throw;
    }
}

// ---- forward execution ----

// `planned`: folders the approved steps before this one create.
void inspectOperation(CoreDatabase &database, const QVariantMap &proposal, const QVariantMap &operation, const QStringList &planned = {})
{
    const QString libraryId = proposal.value(QStringLiteral("libraryId")).toString();
    const QString type = operation.value(QStringLiteral("type")).toString();

    if (type == QStringLiteral("create_file")) {
        (void)Inspection::createTarget(database, libraryId, destinationPath(operation), {}, planned);
        return;
    }

    if (type == QStringLiteral("create_directory")) {
        (void)Inspection::directoryCreateTarget(database, libraryId, destinationPath(operation), planned);
        return;
    }

    if (type == QStringLiteral("patch_file")) {
        const QString source = sourcePath(operation);
        const QString expected = expectedHash(operation);
        const auto inspection = Inspection::textFile(database, libraryId, source);

        if (inspection.sha256 != expected || !hasText(operation, "beforeContent")
            || inspection.content != text(operation, "beforeContent")) {
            throw StaleError{QStringLiteral("The approved patch source \"%1\" changed after proposal review.").arg(source)};
        }

        requireWritablePath(absolutePath(canonicalRoot(database, libraryId), source));
        return;
    }

    if (type == QStringLiteral("rename_file") || type == QStringLiteral("move_file")) {
        const QString source = sourcePath(operation);
        const QString destination = destinationPath(operation);
        const QString expected = expectedHash(operation);
        const auto inspection = Inspection::textFile(database, libraryId, source);

        if (inspection.sha256 != expected) {
            throw StaleError{QStringLiteral("The approved %1 source \"%2\" changed after proposal review.").arg(type, source)};
        }

        (void)Inspection::createTarget(database, libraryId, destination, source, planned);
        requireWritableParent(absolutePath(canonicalRoot(database, libraryId), source));
        return;
    }

    throw CoreError(QStringLiteral("Unsupported AI edit operation type \"%1\".").arg(type));
}

struct Executed
{
    Rollback rollback;
    QString absolutePath; // empty for directories
};

Executed executeOperation(const QString &rootPath, const QString &proposalId, const QVariantMap &operation)
{
    const QString type = operation.value(QStringLiteral("type")).toString();

    if (type == QStringLiteral("create_file")) {
        const QString destination = absolutePath(rootPath, destinationPath(operation));
        Fs::writeExclusive(destination, afterContent(operation));
        return {[destination]() { Fs::unlink(destination); }, destination};
    }

    if (type == QStringLiteral("create_directory")) {
        const QString destination = absolutePath(rootPath, destinationPath(operation));
        Fs::mkdir(destination);
        return {[destination]() { Fs::rmdir(destination); }, QString()};
    }

    if (type == QStringLiteral("patch_file")) {
        const QString source = absolutePath(rootPath, sourcePath(operation));
        const Fs::Mode mode = Fs::mode(source);
        const QString temporary = parentDirectory(source)
            + QStringLiteral("/.%1.archivist-%2-%3.tmp").arg(fileName(source), proposalId, newId());

        try {
            Fs::writeExclusive(temporary, afterContent(operation), mode);
            Fs::rename(temporary, source);
        } catch (...) {
            ignoreErrors([&]() { Fs::unlink(temporary); });
            throw;
        }

        const QString operationId = operation.value(QStringLiteral("id")).toString();
        const bool hasBefore = hasText(operation, "beforeContent");
        const QString before = text(operation, "beforeContent");

        return {
            [source, mode, operationId, hasBefore, before]() {
                if (!hasBefore) {
                    throw CoreError(QStringLiteral("AI edit operation %1 has no rollback content.").arg(operationId));
                }

                const QString rollbackPath =
                    parentDirectory(source) + QStringLiteral("/.%1.archivist-rollback-%2.tmp").arg(fileName(source), newId());

                try {
                    Fs::writeExclusive(rollbackPath, before, mode);
                    Fs::rename(rollbackPath, source);
                } catch (...) {
                    ignoreErrors([&]() { Fs::unlink(rollbackPath); });
                    throw;
                }
            },
            source,
        };
    }

    if (type == QStringLiteral("rename_file") || type == QStringLiteral("move_file")) {
        const QString source = absolutePath(rootPath, sourcePath(operation));
        const QString destination = absolutePath(rootPath, destinationPath(operation));

        if (isCaseOnlyRename(source, destination)) {
            renameCaseOnly(source, destination);
            return {[source, destination]() { renameCaseOnly(destination, source); }, destination};
        }

        Fs::link(source, destination);

        try {
            Fs::unlink(source);
        } catch (...) {
            ignoreErrors([&]() { Fs::unlink(destination); });
            throw;
        }

        return {
            [source, destination]() {
                Fs::link(destination, source);

                try {
                    Fs::unlink(destination);
                } catch (...) {
                    ignoreErrors([&]() { Fs::unlink(source); });
                    throw;
                }
            },
            destination,
        };
    }

    throw CoreError(QStringLiteral("Unsupported AI edit operation type \"%1\".").arg(type));
}

QStringList runRollbacks(const QList<Rollback> &rollbacks)
{
    QStringList errors;

    for (auto iterator = rollbacks.crbegin(); iterator != rollbacks.crend(); ++iterator) {
        try {
            (*iterator)();
        } catch (const std::exception &error) {
            errors.append(errorMessage(error));
        }
    }

    return errors;
}

// ---- undo ----

// `leaving`: what the undo steps before this one take away.
void inspectUndoOperation(CoreDatabase &database, const QVariantMap &proposal, const QVariantMap &operation, const QStringList &leaving = {})
{
    const QString libraryId = proposal.value(QStringLiteral("libraryId")).toString();
    const QString type = operation.value(QStringLiteral("type")).toString();

    if (type == QStringLiteral("create_file") || type == QStringLiteral("patch_file")) {
        const bool created = type == QStringLiteral("create_file");
        const QString path = created ? destinationPath(operation) : sourcePath(operation);
        const auto inspection = Inspection::textFile(database, libraryId, path);

        if (inspection.sha256 != afterHash(operation) || inspection.content != afterContent(operation)) {
            throw StaleError{
                (created ? QStringLiteral("The created file \"%1\" changed after Archivist wrote it.")
                         : QStringLiteral("The patched file \"%1\" changed after Archivist wrote it."))
                    .arg(path),
            };
        }

        requireWritableParent(absolutePath(canonicalRoot(database, libraryId), path));
        return;
    }

    if (type == QStringLiteral("create_directory")) {
        (void)Inspection::emptyDirectory(database, libraryId, destinationPath(operation), leaving);
        return;
    }

    if (type == QStringLiteral("rename_file") || type == QStringLiteral("move_file")) {
        const QString source = sourcePath(operation);
        const QString destination = destinationPath(operation);
        const auto inspection = Inspection::textFile(database, libraryId, destination);

        if (inspection.sha256 != afterHash(operation)) {
            throw StaleError{QStringLiteral("The relocated file \"%1\" changed after Archivist wrote it.").arg(destination)};
        }

        (void)Inspection::createTarget(database, libraryId, source, destination);
        requireWritableParent(absolutePath(canonicalRoot(database, libraryId), destination));
        return;
    }

    throw CoreError(QStringLiteral("Unsupported AI edit operation type \"%1\".").arg(type));
}

Rollback executeUndoOperation(const QString &rootPath, const QString &proposalId, const QVariantMap &operation)
{
    const QString type = operation.value(QStringLiteral("type")).toString();

    if (type == QStringLiteral("create_file")) {
        const QString destination = absolutePath(rootPath, destinationPath(operation));
        const Fs::Mode mode = Fs::mode(destination);
        const QString content = afterContent(operation);
        Fs::unlink(destination);
        return [destination, content, mode]() { Fs::writeExclusive(destination, content, mode); };
    }

    if (type == QStringLiteral("create_directory")) {
        const QString destination = absolutePath(rootPath, destinationPath(operation));
        const Fs::Mode mode = Fs::mode(destination);
        Fs::rmdir(destination);
        return [destination, mode]() { Fs::mkdir(destination, mode); };
    }

    if (type == QStringLiteral("patch_file")) {
        const QString source = absolutePath(rootPath, sourcePath(operation));
        const Fs::Mode mode = Fs::mode(source);
        const QString before = beforeContent(operation);
        const QString after = afterContent(operation);
        const QString temporary = parentDirectory(source)
            + QStringLiteral("/.%1.archivist-undo-%2-%3.tmp").arg(fileName(source), proposalId, newId());

        try {
            Fs::writeExclusive(temporary, before, mode);
            Fs::rename(temporary, source);
        } catch (...) {
            ignoreErrors([&]() { Fs::unlink(temporary); });
            throw;
        }

        return [source, mode, after]() {
            const QString rollbackPath =
                parentDirectory(source) + QStringLiteral("/.%1.archivist-undo-rollback-%2.tmp").arg(fileName(source), newId());

            try {
                Fs::writeExclusive(rollbackPath, after, mode);
                Fs::rename(rollbackPath, source);
            } catch (...) {
                ignoreErrors([&]() { Fs::unlink(rollbackPath); });
                throw;
            }
        };
    }

    if (type == QStringLiteral("rename_file") || type == QStringLiteral("move_file")) {
        const QString restored = absolutePath(rootPath, sourcePath(operation));
        const QString current = absolutePath(rootPath, destinationPath(operation));

        if (isCaseOnlyRename(current, restored)) {
            renameCaseOnly(current, restored);
            return [restored, current]() { renameCaseOnly(restored, current); };
        }

        Fs::link(current, restored);

        try {
            Fs::unlink(current);
        } catch (...) {
            ignoreErrors([&]() { Fs::unlink(restored); });
            throw;
        }

        return [restored, current]() {
            Fs::link(restored, current);

            try {
                Fs::unlink(restored);
            } catch (...) {
                ignoreErrors([&]() { Fs::unlink(current); });
                throw;
            }
        };
    }

    throw CoreError(QStringLiteral("Unsupported AI edit operation type \"%1\".").arg(type));
}

// ---- synchronization ----

QString message(const std::exception &error)
{
    QString text = errorMessage(error);
    return text == QStringLiteral("An unknown AI edit transaction error occurred.")
        ? QStringLiteral("An unknown post-edit synchronization error occurred.")
        : text;
}

QVariantMap warning(const QString &stage, const QString &text)
{
    return {{QStringLiteral("stage"), stage}, {QStringLiteral("message"), text}};
}

QVariantMap synchronize(CoreDatabase &database, const QVariantMap &proposal, bool forward)
{
    const QString expected = forward ? QStringLiteral("completed") : QStringLiteral("undone");
    const QString proposalId = proposal.value(QStringLiteral("id")).toString();
    const QString libraryId = proposal.value(QStringLiteral("libraryId")).toString();

    if (proposal.value(QStringLiteral("status")).toString() != expected) {
        throw CoreError(QStringLiteral("AI edit proposal %1 must be %2 before synchronization.").arg(proposalId, expected));
    }

    const QVariantList operations = operationsWithStatus(proposal, expected);
    QVariantList warnings;
    const QStringList paths = AIEditProposals::affectedPaths(operations);
    const QSet<QString> pathSet(paths.cbegin(), paths.cend());
    QVariantList relocations;

    for (const QVariant &value : operations) {
        const QVariantMap operation = value.toMap();
        const QString type = operation.value(QStringLiteral("type")).toString();

        if ((type != QStringLiteral("rename_file") && type != QStringLiteral("move_file")) || !hasText(operation, "sourcePath")
            || !hasText(operation, "destinationPath")) {
            continue;
        }

        const QString current = forward ? text(operation, "sourcePath") : text(operation, "destinationPath");
        const QString target = forward ? text(operation, "destinationPath") : text(operation, "sourcePath");
        const auto file = LibraryFileRepository::fileByRelativePath(database, libraryId, current);

        if (!file) {
            continue;
        }

        try {
            const QString targetExtension = LibraryFilePolicy::extensionOf(fileName(target));
            const QVariantMap updated = LibraryFileRepository::updateFileLocation(
                database, libraryId, file->value(QStringLiteral("id")).toString(), target, fileName(target), targetExtension
            );

            if (file->value(QStringLiteral("extension")).toString() != targetExtension) {
                LibraryFileRepository::markTextDocument(
                    database,
                    file->value(QStringLiteral("id")).toString(),
                    libraryId,
                    QStringLiteral("unavailable"),
                    file->value(QStringLiteral("modifiedAt")).toString(),
                    file->value(QStringLiteral("sizeBytes")).toLongLong(),
                    QStringLiteral("Reindex required after file extension change.")
                );
            }

            relocations.append(QVariantMap{
                {QStringLiteral("operationId"), operation.value(QStringLiteral("id"))},
                {QStringLiteral("fileId"), updated.value(QStringLiteral("id"))},
                {QStringLiteral("sourcePath"), current},
                {QStringLiteral("destinationPath"), target},
            });
        } catch (const std::exception &error) {
            warnings.append(warning(
                QStringLiteral("catalog-identity"),
                QStringLiteral("Could not preserve catalog identity for %1 → %2: %3").arg(current, target, message(error))
            ));
        }
    }

    QVariant catalog = QVariant::fromValue(nullptr);
    QVariant index = QVariant::fromValue(nullptr);

    try {
        const QVariantMap scanned = LibraryFiles::scan(database, libraryId);
        const QVariantMap scan = scanned.value(QStringLiteral("scan")).toMap();
        const QVariantList files = scanned.value(QStringLiteral("files")).toList();
        const QVariantMap indexResult = scanned.value(QStringLiteral("index")).toMap();
        const QVariantList issues = scanned.value(QStringLiteral("issues")).toList();
        const QVariantList indexIssues = indexResult.value(QStringLiteral("issues")).toList();
        QVariantList affectedFiles;

        for (const QVariant &value : files) {
            const QVariantMap file = value.toMap();

            if (pathSet.contains(file.value(QStringLiteral("relativePath")).toString())) {
                affectedFiles.append(QVariantMap{
                    {QStringLiteral("id"), file.value(QStringLiteral("id"))},
                    {QStringLiteral("relativePath"), file.value(QStringLiteral("relativePath"))},
                    {QStringLiteral("status"), file.value(QStringLiteral("status"))},
                    {QStringLiteral("sizeBytes"), file.value(QStringLiteral("sizeBytes"))},
                    {QStringLiteral("modifiedAt"), file.value(QStringLiteral("modifiedAt"))},
                });
            }
        }

        catalog = QVariantMap{
            {QStringLiteral("scanId"), scan.value(QStringLiteral("id"))},
            {QStringLiteral("scanStatus"), scan.value(QStringLiteral("status"))},
            {QStringLiteral("catalogFileCount"), files.size()},
            {QStringLiteral("affectedFiles"), affectedFiles},
        };

        QVariantMap indexSummary;

        for (const char *key : {"processedFileCount", "unchangedFileCount", "indexedFileCount", "emptyFileCount",
                                "unavailableFileCount", "failedFileCount", "chunkCount"}) {
            indexSummary.insert(QLatin1String(key), indexResult.value(QLatin1String(key)));
        }

        indexSummary.insert(QStringLiteral("issueCount"), indexIssues.size());
        index = indexSummary;

        if (scan.value(QStringLiteral("status")).toString() != QStringLiteral("complete") || !issues.isEmpty()) {
            warnings.append(warning(
                QStringLiteral("catalog-index"),
                QStringLiteral("Library catalog refresh completed with %1 reported scan issue(s).").arg(issues.size())
            ));
        }

        const int failed = indexResult.value(QStringLiteral("failedFileCount")).toInt();

        if (failed > 0 || !indexIssues.isEmpty()) {
            warnings.append(warning(
                QStringLiteral("catalog-index"),
                QStringLiteral("Library text indexing completed with %1 failed file(s) and %2 reported issue(s).")
                    .arg(failed)
                    .arg(indexIssues.size())
            ));
        }
    } catch (const std::exception &error) {
        warnings.append(warning(QStringLiteral("catalog-index"), message(error)));
    }

    QVariant directories = QVariant::fromValue(nullptr);

    try {
        const QStringList directoryPaths = LibraryFiles::directories(database, libraryId);
        QSet<QString> relevant;

        for (const QString &path : paths) {
            const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));

            if (slash > 0) {
                relevant.insert(path.left(slash));
            }
        }

        for (const QVariant &value : operations) {
            const QVariantMap operation = value.toMap();

            if (operation.value(QStringLiteral("type")).toString() == QStringLiteral("create_directory") && hasText(operation, "destinationPath")) {
                relevant.insert(text(operation, "destinationPath"));
            }
        }

        QVariantList affected;

        for (const QString &path : directoryPaths) {
            if (relevant.contains(path)) {
                affected.append(path);
            }
        }

        directories = QVariantMap{{QStringLiteral("count"), directoryPaths.size()}, {QStringLiteral("affectedDirectories"), affected}};
    } catch (const std::exception &error) {
        warnings.append(warning(QStringLiteral("directories"), message(error)));
    }

    QVariant gitStatus = QVariant::fromValue(nullptr);

    try {
        gitStatus = LibraryFiles::gitStatus(database, libraryId);
    } catch (const std::exception &error) {
        warnings.append(warning(QStringLiteral("git-status"), message(error)));
    }

    return {
        {QStringLiteral("status"), warnings.isEmpty() ? QStringLiteral("synchronized") : QStringLiteral("warning")},
        {QStringLiteral("affectedPaths"), toVariantList(paths)},
        {QStringLiteral("relocations"), relocations},
        {QStringLiteral("catalog"), catalog},
        {QStringLiteral("directories"), directories},
        {QStringLiteral("index"), index},
        {QStringLiteral("gitStatus"), gitStatus},
        {QStringLiteral("warnings"), warnings},
    };
}

QVariantMap synchronizationPayload(const QVariantMap &result)
{
    QVariant catalog = QVariant::fromValue(nullptr);
    QVariant git = QVariant::fromValue(nullptr);

    if (result.value(QStringLiteral("catalog")).typeId() == QMetaType::QVariantMap) {
        const QVariantMap value = result.value(QStringLiteral("catalog")).toMap();
        catalog = QVariantMap{
            {QStringLiteral("scanId"), value.value(QStringLiteral("scanId"))},
            {QStringLiteral("scanStatus"), value.value(QStringLiteral("scanStatus"))},
            {QStringLiteral("catalogFileCount"), value.value(QStringLiteral("catalogFileCount"))},
            {QStringLiteral("affectedFileCount"), value.value(QStringLiteral("affectedFiles")).toList().size()},
        };
    }

    if (result.value(QStringLiteral("gitStatus")).typeId() == QMetaType::QVariantMap) {
        const QVariantMap value = result.value(QStringLiteral("gitStatus")).toMap();
        git = QVariantMap{
            {QStringLiteral("repository"), value.value(QStringLiteral("repository"))},
            {QStringLiteral("branch"), value.value(QStringLiteral("branch"))},
            {QStringLiteral("dirty"), value.value(QStringLiteral("dirty"))},
            {QStringLiteral("entryCount"), value.value(QStringLiteral("entries")).toList().size()},
            {QStringLiteral("counts"), value.value(QStringLiteral("counts"))},
        };
    }

    return {
        {QStringLiteral("affectedPaths"), result.value(QStringLiteral("affectedPaths"))},
        {QStringLiteral("relocations"), result.value(QStringLiteral("relocations"))},
        {QStringLiteral("catalog"), catalog},
        {QStringLiteral("directories"), result.value(QStringLiteral("directories"))},
        {QStringLiteral("index"), result.value(QStringLiteral("index"))},
        {QStringLiteral("gitStatus"), git},
        {QStringLiteral("warningCount"), result.value(QStringLiteral("warnings")).toList().size()},
        {QStringLiteral("warnings"), result.value(QStringLiteral("warnings"))},
    };
}

QVariantList uniquePaths(const QVariantList &changes)
{
    QVariantList result;

    for (const QVariant &change : changes) {
        for (const char *key : {"sourcePath", "destinationPath"}) {
            const QVariant value = change.toMap().value(QLatin1String(key));

            if (value.typeId() == QMetaType::QString && !result.contains(value)) {
                result.append(value);
            }
        }
    }

    return result;
}
}

namespace
{
// Records what an approved (or undone) AI edit did to the worktree's files in
// the workspace change journal. These are changes Archivist performed itself
// on the agent's behalf, so they carry the run, chat, agent and proposal. The
// journal is a record, not part of the transaction: a failure here never undoes
// or fails the edit.
void journalEditChanges(CoreDatabase &database, const QVariantMap &proposal, const QVariantList &changes, bool undo)
{
    const QString libraryId = proposal.value(QStringLiteral("libraryId")).toString();

    if (libraryId.isEmpty()) {
        return;
    }

    QList<WorkspaceChangeJournal::Event> events;

    for (const QVariant &value : changes) {
        const QVariantMap change = value.toMap();
        const QString type = change.value(QStringLiteral("type")).toString();
        const QString source = isNullish(change.value(QStringLiteral("sourcePath"))) ? QString() : change.value(QStringLiteral("sourcePath")).toString();
        const QString destination =
            isNullish(change.value(QStringLiteral("destinationPath"))) ? QString() : change.value(QStringLiteral("destinationPath")).toString();
        WorkspaceChangeJournal::Event event;
        event.evidence = QStringLiteral("performed");
        event.actorType = QStringLiteral("agent");
        event.actorId = proposal.value(QStringLiteral("agentId")).toString();
        event.runId = proposal.value(QStringLiteral("runId")).toString();
        event.chatId = proposal.value(QStringLiteral("chatId")).toString();
        event.proposalId = proposal.value(QStringLiteral("id")).toString();
        event.details = {
            {QStringLiteral("operationId"), change.value(QStringLiteral("operationId"))},
            {QStringLiteral("operationType"), type},
            {QStringLiteral("direction"), undo ? QStringLiteral("undo") : QStringLiteral("apply")},
            {QStringLiteral("approvedBy"), QStringLiteral("user")},
        };

        if (type == QStringLiteral("rename_file") || type == QStringLiteral("move_file")) {
            event.kind = QStringLiteral("file.renamed");
            event.previousPath = source;
            event.path = destination;
        } else if (type == QStringLiteral("patch_file")) {
            event.kind = QStringLiteral("file.modified");
            event.path = source;
        } else if (undo) {
            event.kind = QStringLiteral("file.deleted");
            event.path = source;

            if (type == QStringLiteral("create_directory")) {
                event.details.insert(QStringLiteral("directory"), true);
            }
        } else {
            event.kind = type == QStringLiteral("create_directory") ? QStringLiteral("directory.created") : QStringLiteral("file.created");
            event.path = destination;
        }

        const QVariant hash = change.value(undo ? QStringLiteral("restoredHash") : QStringLiteral("afterHash"));
        event.afterHash = isNullish(hash) ? QString() : hash.toString();
        events.append(event);
    }

    try {
        WorkspaceChangeJournal::appendAll(database, libraryId, events);
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Workspace journal] AI edit changes were not recorded:" << errorMessage(error);
    }
}
}

namespace AIEditTransactions
{
QVariantMap reject(CoreDatabase &database, const QString &proposalId, const EventSink &sink)
{
    const QVariantMap rejected = AIEditProposals::reject(database, proposalId);
    sink(rejected.value(QStringLiteral("runId")).toString(), QStringLiteral("edit.rejected"), {
        {QStringLiteral("proposalId"), rejected.value(QStringLiteral("id"))},
        {QStringLiteral("operationIds"), ids(rejected.value(QStringLiteral("operations")).toList())},
    });
    return rejected;
}

QVariantMap approve(CoreDatabase &database, const QString &proposalId, const std::optional<QStringList> &selected, const EventSink &sink)
{
    const QVariantMap executing = AIEditProposals::beginExecution(database, proposalId, selected);
    const QString runId = executing.value(QStringLiteral("runId")).toString();
    const QString libraryId = executing.value(QStringLiteral("libraryId")).toString();
    const QVariantList approved = operationsWithStatus(executing, QStringLiteral("approved"));
    const QVariantList approvedIds = ids(approved);
    const QVariantList rejectedIds = ids(operationsWithStatus(executing, QStringLiteral("rejected")));

    sink(runId, QStringLiteral("edit.approved"), {
        {QStringLiteral("proposalId"), proposalId},
        {QStringLiteral("approvedOperationIds"), approvedIds},
        {QStringLiteral("rejectedOperationIds"), rejectedIds},
        {QStringLiteral("partial"), !rejectedIds.isEmpty()},
    });

    QString rootPath;

    try {
        if (approved.isEmpty()) {
            throw CoreError(QStringLiteral("This AI edit proposal has no approved operations."));
        }

        // Before the first write every step is checked against the disk
        // as it will be when its turn comes: a folder an approved step
        // before it creates counts as there.
        QStringList planned;
        for (const QVariant &operation : approved) {
            const QVariantMap map = operation.toMap();
            staleOnFailure([&]() { inspectOperation(database, executing, map, planned); });
            if (map.value(QStringLiteral("type")).toString() == QStringLiteral("create_directory")) {
                planned.append(map.value(QStringLiteral("destinationPath")).toString());
            }
        }

        rootPath = canonicalRoot(database, libraryId);
    } catch (const StaleError &error) {
        AIEditProposals::markStale(database, proposalId, error.message);
        sink(runId, QStringLiteral("edit.stale"), {
            {QStringLiteral("proposalId"), proposalId},
            {QStringLiteral("approvedOperationIds"), approvedIds},
            {QStringLiteral("message"), error.message},
            {QStringLiteral("writesPerformed"), false},
            {QStringLiteral("writesRetained"), false},
        });
        throw CoreError(
            QStringLiteral("The AI edit proposal is stale and was not executed."),
            {{QStringLiteral("proposalId"), proposalId}, {QStringLiteral("cause"), error.message}}
        );
    } catch (const std::exception &error) {
        const QString cause = errorMessage(error);
        AIEditProposals::markStale(database, proposalId, cause);
        sink(runId, QStringLiteral("edit.stale"), {
            {QStringLiteral("proposalId"), proposalId},
            {QStringLiteral("approvedOperationIds"), approvedIds},
            {QStringLiteral("message"), cause},
            {QStringLiteral("writesPerformed"), false},
            {QStringLiteral("writesRetained"), false},
        });
        throw CoreError(
            QStringLiteral("The AI edit proposal is stale and was not executed."),
            {{QStringLiteral("proposalId"), proposalId}, {QStringLiteral("cause"), cause}}
        );
    }

    sink(runId, QStringLiteral("edit.verified"), {
        {QStringLiteral("proposalId"), proposalId},
        {QStringLiteral("approvedOperationIds"), approvedIds},
        {QStringLiteral("writesPerformed"), false},
        {QStringLiteral("writesRetained"), false},
    });

    QList<Rollback> rollbacks;
    QHash<QString, QVariant> afterHashes;
    QVariantMap afterHashObject;

    const auto failWith = [&](const QString &cause, bool stale) {
        const QStringList rollbackErrors = runRollbacks(rollbacks);

        if (!rollbackErrors.isEmpty()) {
            const QString text = QStringLiteral("AI edit execution could not be rolled back completely: %1").arg(rollbackErrors.join(QStringLiteral("; ")));
            AIEditProposals::markFailed(database, proposalId, QStringLiteral("rollback_failed"), text);
            sink(runId, QStringLiteral("edit.failed"), {
                {QStringLiteral("proposalId"), proposalId},
                {QStringLiteral("approvedOperationIds"), approvedIds},
                {QStringLiteral("errorCode"), QStringLiteral("rollback_failed")},
                {QStringLiteral("message"), text},
                {QStringLiteral("writesPerformed"), !rollbacks.isEmpty()},
                {QStringLiteral("writesRetained"), true},
                {QStringLiteral("rollbackErrors"), toVariantList(rollbackErrors)},
            });
            throw CoreError(
                QStringLiteral("The AI edit transaction failed and rollback was incomplete."),
                {{QStringLiteral("proposalId"), proposalId}, {QStringLiteral("cause"), cause}, {QStringLiteral("rollbackErrors"), toVariantList(rollbackErrors)}}
            );
        }

        if (stale) {
            AIEditProposals::markStale(database, proposalId, cause);
            sink(runId, QStringLiteral("edit.stale"), {
                {QStringLiteral("proposalId"), proposalId},
                {QStringLiteral("approvedOperationIds"), approvedIds},
                {QStringLiteral("message"), cause},
                {QStringLiteral("writesPerformed"), !rollbacks.isEmpty()},
                {QStringLiteral("writesRetained"), false},
                {QStringLiteral("rolledBackOperationCount"), rollbacks.size()},
            });
            throw CoreError(
                QStringLiteral("The AI edit proposal became stale and was rolled back."),
                {{QStringLiteral("proposalId"), proposalId}, {QStringLiteral("cause"), cause}}
            );
        }

        AIEditProposals::markFailed(database, proposalId, QStringLiteral("execution_failed"), cause);
        sink(runId, QStringLiteral("edit.failed"), {
            {QStringLiteral("proposalId"), proposalId},
            {QStringLiteral("approvedOperationIds"), approvedIds},
            {QStringLiteral("errorCode"), QStringLiteral("execution_failed")},
            {QStringLiteral("message"), cause},
            {QStringLiteral("writesPerformed"), !rollbacks.isEmpty()},
            {QStringLiteral("writesRetained"), false},
            {QStringLiteral("rolledBackOperationCount"), rollbacks.size()},
        });
        throw CoreError(
            QStringLiteral("The AI edit transaction failed and was rolled back."),
            {{QStringLiteral("proposalId"), proposalId}, {QStringLiteral("cause"), cause}}
        );
    };

    try {
        for (const QVariant &value : approved) {
            const QVariantMap operation = value.toMap();
            staleOnFailure([&]() { inspectOperation(database, executing, operation); });
            Executed executed;

            try {
                executed = executeOperation(rootPath, proposalId, operation);
            } catch (const FsError &error) {
                if (isStaleFilesystemError(error)) {
                    throw StaleError{error.message()};
                }

                throw;
            }

            rollbacks.append(executed.rollback);
            const QVariant hash = executed.absolutePath.isEmpty() ? QVariant::fromValue(nullptr) : QVariant(hashFile(executed.absolutePath));
            const QString operationId = operation.value(QStringLiteral("id")).toString();
            afterHashes.insert(operationId, hash);
            afterHashObject.insert(operationId, hash);
        }

        AIEditProposals::completeExecution(database, proposalId, afterHashes);
    } catch (const StaleError &error) {
        failWith(error.message, true);
    } catch (const std::exception &error) {
        failWith(errorMessage(error), false);
    }

    const QVariantMap completed = AIEditProposals::requireProposal(database, proposalId);
    QVariantList changes;

    for (const QVariant &value : approved) {
        const QVariantMap operation = value.toMap();
        changes.append(QVariantMap{
            {QStringLiteral("operationId"), operation.value(QStringLiteral("id"))},
            {QStringLiteral("type"), operation.value(QStringLiteral("type"))},
            {QStringLiteral("sourcePath"), operation.value(QStringLiteral("sourcePath"))},
            {QStringLiteral("destinationPath"), operation.value(QStringLiteral("destinationPath"))},
            {QStringLiteral("afterHash"), afterHashes.value(operation.value(QStringLiteral("id")).toString(), QVariant::fromValue(nullptr))},
        });
    }

    sink(runId, QStringLiteral("edit.completed"), {
        {QStringLiteral("proposalId"), proposalId},
        {QStringLiteral("completedOperationIds"), approvedIds},
        {QStringLiteral("rejectedOperationIds"), rejectedIds},
        {QStringLiteral("changes"), changes},
        {QStringLiteral("affectedPaths"), uniquePaths(changes)},
        {QStringLiteral("afterHashes"), afterHashObject},
        {QStringLiteral("writesPerformed"), true},
        {QStringLiteral("writesRetained"), true},
    });
    journalEditChanges(database, completed, changes, false);

    const QVariantMap synchronization = synchronize(database, completed, true);
    QVariantMap payload = synchronizationPayload(synchronization);
    payload.insert(QStringLiteral("proposalId"), proposalId);
    sink(
        runId,
        synchronization.value(QStringLiteral("status")).toString() == QStringLiteral("synchronized") ? QStringLiteral("edit.synchronized")
                                                                                                     : QStringLiteral("edit.sync_warning"),
        payload
    );

    return {{QStringLiteral("proposal"), completed}, {QStringLiteral("synchronization"), synchronization}};
}

QVariantMap undo(CoreDatabase &database, const QString &proposalId, const EventSink &sink)
{
    const QVariantMap executing = AIEditProposals::beginUndo(database, proposalId);
    const QString runId = executing.value(QStringLiteral("runId")).toString();
    const QString libraryId = executing.value(QStringLiteral("libraryId")).toString();
    const QVariantList operations = operationsWithStatus(executing, QStringLiteral("completed"), true);
    const QVariantList operationIds = ids(operations);
    QString rootPath;

    const auto staleBeforeWrites = [&](const QString &cause) {
        AIEditProposals::restoreAfterUndoFailure(database, proposalId);
        sink(runId, QStringLiteral("edit.undo_stale"), {
            {QStringLiteral("proposalId"), proposalId},
            {QStringLiteral("operationIds"), operationIds},
            {QStringLiteral("message"), cause},
            {QStringLiteral("writesPerformed"), false},
            {QStringLiteral("forwardChangesRetained"), true},
        });
        throw CoreError(
            QStringLiteral("The completed AI edit transaction is stale and was not undone."),
            {{QStringLiteral("proposalId"), proposalId}, {QStringLiteral("cause"), cause}}
        );
    };

    try {
        if (operations.isEmpty()) {
            throw CoreError(QStringLiteral("This AI edit transaction has no completed operations to undo."));
        }

        // Newest first: a folder the transaction made may still hold what
        // it put there, which the steps before it in this order take away.
        QStringList leaving;
        for (const QVariant &operation : operations) {
            const QVariantMap map = operation.toMap();
            staleOnFailure([&]() { inspectUndoOperation(database, executing, map, leaving); });
            if (map.value(QStringLiteral("type")).toString() != QStringLiteral("patch_file") && hasText(map, "destinationPath")) {
                leaving.append(map.value(QStringLiteral("destinationPath")).toString());
            }
        }

        rootPath = canonicalRoot(database, libraryId);
    } catch (const StaleError &error) {
        staleBeforeWrites(error.message);
    } catch (const std::exception &error) {
        staleBeforeWrites(errorMessage(error));
    }

    sink(runId, QStringLiteral("edit.undo_verified"), {
        {QStringLiteral("proposalId"), proposalId},
        {QStringLiteral("operationIds"), operationIds},
        {QStringLiteral("writesPerformed"), false},
        {QStringLiteral("forwardChangesRetained"), true},
    });

    QList<Rollback> rollbacks;

    const auto failWith = [&](const QString &cause, bool stale) {
        const QStringList rollbackErrors = runRollbacks(rollbacks);

        if (!rollbackErrors.isEmpty()) {
            const QString text = QStringLiteral("AI edit undo could not be rolled back completely: %1").arg(rollbackErrors.join(QStringLiteral("; ")));
            AIEditProposals::markUndoFailed(database, proposalId, QStringLiteral("undo_rollback_failed"), text);
            sink(runId, QStringLiteral("edit.undo_failed"), {
                {QStringLiteral("proposalId"), proposalId},
                {QStringLiteral("operationIds"), operationIds},
                {QStringLiteral("errorCode"), QStringLiteral("undo_rollback_failed")},
                {QStringLiteral("message"), text},
                {QStringLiteral("writesPerformed"), !rollbacks.isEmpty()},
                {QStringLiteral("forwardChangesRetained"), false},
                {QStringLiteral("rollbackErrors"), toVariantList(rollbackErrors)},
            });
            throw CoreError(
                QStringLiteral("The AI edit undo failed and rollback was incomplete."),
                {{QStringLiteral("proposalId"), proposalId}, {QStringLiteral("cause"), cause}, {QStringLiteral("rollbackErrors"), toVariantList(rollbackErrors)}}
            );
        }

        AIEditProposals::restoreAfterUndoFailure(database, proposalId);

        if (stale) {
            sink(runId, QStringLiteral("edit.undo_stale"), {
                {QStringLiteral("proposalId"), proposalId},
                {QStringLiteral("operationIds"), operationIds},
                {QStringLiteral("message"), cause},
                {QStringLiteral("writesPerformed"), !rollbacks.isEmpty()},
                {QStringLiteral("forwardChangesRetained"), true},
                {QStringLiteral("rolledBackOperationCount"), rollbacks.size()},
            });
            throw CoreError(
                QStringLiteral("The completed AI edit transaction became stale and was not undone."),
                {{QStringLiteral("proposalId"), proposalId}, {QStringLiteral("cause"), cause}}
            );
        }

        sink(runId, QStringLiteral("edit.undo_failed"), {
            {QStringLiteral("proposalId"), proposalId},
            {QStringLiteral("operationIds"), operationIds},
            {QStringLiteral("errorCode"), QStringLiteral("undo_failed")},
            {QStringLiteral("message"), cause},
            {QStringLiteral("writesPerformed"), !rollbacks.isEmpty()},
            {QStringLiteral("forwardChangesRetained"), true},
            {QStringLiteral("rolledBackOperationCount"), rollbacks.size()},
        });
        throw CoreError(
            QStringLiteral("The AI edit undo failed and its partial reversals were rolled back."),
            {{QStringLiteral("proposalId"), proposalId}, {QStringLiteral("cause"), cause}}
        );
    };

    try {
        for (const QVariant &value : operations) {
            const QVariantMap operation = value.toMap();
            staleOnFailure([&]() { inspectUndoOperation(database, executing, operation); });

            try {
                rollbacks.append(executeUndoOperation(rootPath, proposalId, operation));
            } catch (const FsError &error) {
                if (isStaleFilesystemError(error)) {
                    throw StaleError{error.message()};
                }

                throw;
            }
        }
    } catch (const StaleError &error) {
        failWith(error.message, true);
    } catch (const std::exception &error) {
        failWith(errorMessage(error), false);
    }

    const QVariantMap undone = AIEditProposals::completeUndo(database, proposalId);
    QVariantList changes;

    for (const QVariant &value : operations) {
        const QVariantMap operation = value.toMap();
        const QString type = operation.value(QStringLiteral("type")).toString();
        QVariantMap change{{QStringLiteral("operationId"), operation.value(QStringLiteral("id"))}, {QStringLiteral("type"), type}};

        if (type == QStringLiteral("rename_file") || type == QStringLiteral("move_file")) {
            change.insert(QStringLiteral("sourcePath"), operation.value(QStringLiteral("destinationPath")));
            change.insert(QStringLiteral("destinationPath"), operation.value(QStringLiteral("sourcePath")));
            change.insert(QStringLiteral("restoredHash"), operation.value(QStringLiteral("expectedHash")));
        } else if (type == QStringLiteral("patch_file")) {
            change.insert(QStringLiteral("sourcePath"), operation.value(QStringLiteral("sourcePath")));
            change.insert(QStringLiteral("destinationPath"), operation.value(QStringLiteral("destinationPath")));
            change.insert(QStringLiteral("restoredHash"), operation.value(QStringLiteral("expectedHash")));
        } else {
            change.insert(QStringLiteral("sourcePath"), operation.value(QStringLiteral("destinationPath")));
            change.insert(QStringLiteral("destinationPath"), QVariant::fromValue(nullptr));
            change.insert(QStringLiteral("restoredHash"), QVariant::fromValue(nullptr));
        }

        changes.append(change);
    }

    sink(runId, QStringLiteral("edit.undone"), {
        {QStringLiteral("proposalId"), proposalId},
        {QStringLiteral("undoneOperationIds"), operationIds},
        {QStringLiteral("changes"), changes},
        {QStringLiteral("affectedPaths"), uniquePaths(changes)},
        {QStringLiteral("writesPerformed"), true},
        {QStringLiteral("forwardChangesRetained"), false},
    });
    journalEditChanges(database, undone, changes, true);

    const QVariantMap synchronization = synchronize(database, undone, false);
    QVariantMap payload = synchronizationPayload(synchronization);
    payload.insert(QStringLiteral("proposalId"), proposalId);
    payload.insert(QStringLiteral("direction"), QStringLiteral("undo"));
    sink(
        runId,
        synchronization.value(QStringLiteral("status")).toString() == QStringLiteral("synchronized") ? QStringLiteral("edit.synchronized")
                                                                                                     : QStringLiteral("edit.sync_warning"),
        payload
    );

    return {{QStringLiteral("proposal"), undone}, {QStringLiteral("synchronization"), synchronization}};
}
}
