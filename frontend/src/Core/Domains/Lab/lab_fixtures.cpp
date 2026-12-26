#include "Core/Domains/Lab/lab_fixtures.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/Agents/agent_defaults.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Knowledge/knowledge_repository.h"
#include "Core/Domains/Knowledge/knowledge_types.h"
#include "Core/Domains/Lab/lab_mock_models.h"
#include "Core/Domains/Lab/lab_timeline.h"
#include "Core/Domains/Memory/memory_formation.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Domains/Orchestration/harness_profile.h"
#include "Core/Domains/Retrieval/embedding_config.h"
#include "Core/Domains/Retrieval/embedding_index.h"
#include "Core/Domains/UserIntelligence/user_hats.h"
#include "Core/Domains/UserIntelligence/user_observations.h"
#include "Core/core_error.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

#include <algorithm>

namespace Lab::Fixtures
{
namespace
{
// A Library the dataset marks `git: true` becomes a repository with one
// commit, by a fixed author at a fixed time, so Git tools see the same
// history in every run, and `git status` and `git diff` have something to
// show: files listed in `uncommitted` are left out of the commit (untracked),
// and the files under `committedFrom` (a dataset folder) are committed in
// place of the Library's own, which then show as changed.
bool commitLibrary(const QString &root, const QStringList &uncommitted, const QString &committedFrom, QString *error)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (const QString &key : {QStringLiteral("GIT_AUTHOR_DATE"), QStringLiteral("GIT_COMMITTER_DATE")}) {
        environment.insert(key, QStringLiteral("2026-01-01T00:00:00Z"));
    }
    for (const QString &key : {QStringLiteral("GIT_AUTHOR_NAME"), QStringLiteral("GIT_COMMITTER_NAME")}) {
        environment.insert(key, QStringLiteral("Lab fixture"));
    }
    for (const QString &key : {QStringLiteral("GIT_AUTHOR_EMAIL"), QStringLiteral("GIT_COMMITTER_EMAIL")}) {
        environment.insert(key, QStringLiteral("lab@archivist.invalid"));
    }
    environment.insert(QStringLiteral("GIT_CONFIG_NOSYSTEM"), QStringLiteral("1"));
    environment.insert(QStringLiteral("GIT_CONFIG_GLOBAL"), QStringLiteral("/dev/null"));
    // Library files are copied read-only (copyTree); Windows can't delete or
    // rewrite a read-only file, so each step makes its file writable first
    // and the committed tree is made read-only again at the end.
    const auto writable = [](const QString &path) { QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner); };
    QString failed;
    const auto step = [&failed](bool done, const QString &what) {
        if (!done && failed.isEmpty()) {
            failed = what;
        }
        return done;
    };
    // Keep the uncommitted files aside while committing, then put them back.
    const QString aside = root + QStringLiteral(".uncommitted");
    for (const QString &file : uncommitted) {
        QDir().mkpath(QFileInfo(QDir(aside).filePath(file)).absolutePath());
        step(QFile::rename(QDir(root).filePath(file), QDir(aside).filePath(file)), QStringLiteral("set aside %1").arg(file));
    }
    QHash<QString, QByteArray> working;
    if (!committedFrom.isEmpty()) {
        QDirIterator files(committedFrom, QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString committed = files.next();
            const QString relative = QDir(committedFrom).relativeFilePath(committed);
            QFile current(QDir(root).filePath(relative));
            working.insert(relative, current.open(QIODevice::ReadOnly) ? current.readAll() : QByteArray());
            current.close();
            if (current.exists()) {
                writable(current.fileName());
                step(QFile::remove(current.fileName()), QStringLiteral("replace %1").arg(relative));
            }
            QDir().mkpath(QFileInfo(current.fileName()).absolutePath());
            step(QFile::copy(committed, current.fileName()), QStringLiteral("copy the committed %1").arg(relative));
            writable(current.fileName());
        }
    }
    const auto git = [&](const QStringList &arguments) {
        QProcess process;
        process.setProcessEnvironment(environment);
        process.setWorkingDirectory(root);
        process.start(QStringLiteral("git"), arguments);
        const bool done = process.waitForFinished(30000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
        return step(done, QStringLiteral("git %1 (%2)").arg(arguments.first(), QString::fromUtf8(process.readAllStandardError()).trimmed().left(300)));
    };
    bool ok = failed.isEmpty() && git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")})
              && git({QStringLiteral("add"), QStringLiteral("-A")}) && git({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("Initial version")});
    for (const QString &file : uncommitted) {
        QDir().mkpath(QFileInfo(QDir(root).filePath(file)).absolutePath());
        ok = step(QFile::rename(QDir(aside).filePath(file), QDir(root).filePath(file)), QStringLiteral("put back %1").arg(file)) && ok;
    }
    for (auto it = working.constBegin(); it != working.constEnd(); ++it) {
        QFile file(QDir(root).filePath(it.key()));
        ok = step(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(it.value()) == it.value().size(),
                  QStringLiteral("restore the working %1").arg(it.key())) && ok;
        file.close();
        QFile::setPermissions(file.fileName(), QFile::ReadOwner | QFile::ReadGroup | QFile::ReadOther);
    }
    QDir(aside).removeRecursively();
    ok = ok && failed.isEmpty();
    if (!ok && error) {
        *error = QStringLiteral("Couldn't make %1 a Git repository (is git installed?): %2 failed.").arg(QFileInfo(root).fileName(), failed);
    }
    return ok;
}

bool copyTree(const QString &from, const QString &to, QString *error)
{
    QDir().mkpath(to);
    // Only what is really inside the Library folder is copied: a link that
    // leads elsewhere is refused (the dataset check refuses it first).
    const QString root = QFileInfo(from).canonicalFilePath();
    QDirIterator it(from, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString source = it.next();
        const QString real = QFileInfo(source).canonicalFilePath();
        if (root.isEmpty() || real.isEmpty() || !real.startsWith(root + QLatin1Char('/'))) {
            if (error) {
                *error = QStringLiteral("%1 leads out of its Library folder; nothing was copied from outside.").arg(source);
            }
            return false;
        }
        const QString target = QDir(to).filePath(QDir(from).relativeFilePath(source));
        QDir().mkpath(QFileInfo(target).absolutePath());
        if (!QFile::copy(source, target)) {
            if (error) {
                *error = QStringLiteral("Can't copy %1 into the experiment profile.").arg(source);
            }
            return false;
        }
        // Read-only: trials share these files, and none may change them for the others.
        QFile::setPermissions(target, QFile::ReadOwner | QFile::ReadGroup | QFile::ReadOther);
    }
    return true;
}

void indexSemantically(CoreDatabase &database, const QString &libraryId)
{
    // The scripted embedding model, written straight into the index the
    // production retriever reads (the same rows EmbeddingIndexer writes).
    const Retrieval::EmbeddingConfig config = Retrieval::currentEmbeddingConfig();
    EmbeddingIndex::setLibraryEnabled(database, libraryId, true);
    for (const EmbeddingIndex::SourceText &source : EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100000)) {
        EmbeddingIndex::storeVector(database, source.contentHash, config, Mock::embed(source.content, config.dimensions), Mock::estimateTokens(source.content));
        EmbeddingIndex::upsertSource(database, source);
    }
}

void seed(CoreDatabase &database, const QString &chatId, const QVariantList &messages, int *count)
{
    for (const QVariant &item : messages) {
        const QVariantMap message = item.toMap();
        const QString role = message.value(QStringLiteral("role")).toString() == QStringLiteral("assistant") ? QStringLiteral("assistant") : QStringLiteral("user");
        ChatRepository::insertMessage(database, chatId, role, message.value(QStringLiteral("content")).toString(), QStringLiteral("complete"));
        if (count) {
            ++*count;
        }
    }
}

QSet<QString> conversationsUsedByCases(const Dataset &dataset)
{
    QSet<QString> used;
    for (const QVariant &item : dataset.cases) {
        const QString id = item.toMap().value(QStringLiteral("conversation")).toString();
        if (!id.isEmpty()) {
            used.insert(id);
        }
    }
    return used;
}
} // namespace

QVariantMap Snapshot::describe() const
{
    QVariantMap libraries;
    for (auto it = libraryIds.constBegin(); it != libraryIds.constEnd(); ++it) {
        libraries.insert(it.key(), it.value());
    }
    QVariantMap hats;
    for (auto it = hatIds.constBegin(); it != hatIds.constEnd(); ++it) {
        hats.insert(it.key(), it.value());
    }
    return {{QStringLiteral("directory"), directory}, {QStringLiteral("libraries"), libraries}, {QStringLiteral("hats"), hats},
            {QStringLiteral("contentHash"), contentHash}};
}

std::optional<Snapshot> buildSnapshot(const Dataset &dataset, const QString &directory, const QHash<QString, QStringList> &models, QString *error, int checkpoint, const Former &former)
{
    if (!dataset.timeline.isEmpty() && checkpoint <= 0) {
        if (error) {
            *error = QStringLiteral("Dataset %1 has a timeline: choose the checkpoint to replay to (dataset.checkpoint).").arg(dataset.id());
        }
        return std::nullopt;
    }
    QString profileError;
    const auto prepared = HarnessProfile::prepare(directory, &profileError);
    if (!prepared) {
        if (error) {
            *error = profileError;
        }
        return std::nullopt;
    }
    Snapshot snapshot;
    snapshot.directory = *prepared;
    snapshot.librariesDirectory = QDir(snapshot.directory).filePath(QStringLiteral("libraries"));
    const QString workingPath = QDir(snapshot.directory).filePath(QStringLiteral("build.db"));
    snapshot.databasePath = QDir(snapshot.directory).filePath(QStringLiteral("snapshot.db"));

    try {
        CoreDatabase database;
        database.open(workingPath);
        database.runMigrations();

        const QString cachePath = ModelCatalogCache::cachePathForDatabase(workingPath);
        for (auto it = models.constBegin(); it != models.constEnd(); ++it) {
            QVariantList entries;
            for (const QString &model : it.value()) {
                entries.append(QVariantMap{{QStringLiteral("modelId"), model}, {QStringLiteral("createdAt"), 0}, {QStringLiteral("ownedBy"), it.key()}});
            }
            ModelCatalogCache::registerModels(cachePath, it.key(), entries);
        }

        for (const QVariant &item : dataset.manifest.value(QStringLiteral("libraries")).toList()) {
            const QVariantMap library = item.toMap();
            const QString id = library.value(QStringLiteral("id")).toString();
            const QString target = QDir(snapshot.librariesDirectory).filePath(id);
            if (!copyTree(QDir(dataset.directory).filePath(library.value(QStringLiteral("path")).toString()), target, error)) {
                return std::nullopt;
            }
            if (library.value(QStringLiteral("git")).toBool()
                && !commitLibrary(target, library.value(QStringLiteral("uncommitted")).toStringList(),
                                  library.value(QStringLiteral("committedFrom")).toString().isEmpty()
                                      ? QString()
                                      : QDir(dataset.directory).filePath(library.value(QStringLiteral("committedFrom")).toString()),
                                  error)) {
                return std::nullopt;
            }
            const QString libraryId = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), target}, {QStringLiteral("name"), id}})
                                          .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
            LibraryFiles::scan(database, libraryId);
            indexSemantically(database, libraryId);
            snapshot.libraryIds.insert(id, libraryId);
            snapshot.datasetLibrary.insert(libraryId, id);
        }

        for (const QVariant &item : dataset.manifest.value(QStringLiteral("hats")).toList()) {
            const QVariantMap hat = item.toMap();
            QVariantMap input{{QStringLiteral("name"), hat.value(QStringLiteral("name"))}};
            for (const QString &key : {QStringLiteral("communication"), QStringLiteral("workingStyle"), QStringLiteral("about"), QStringLiteral("description")}) {
                if (!hat.value(key).toString().isEmpty()) {
                    input.insert(key, hat.value(key));
                }
            }
            snapshot.hatIds.insert(hat.value(QStringLiteral("id")).toString(), UserHats::createHat(database, input).value(QStringLiteral("id")).toString());
        }

        snapshot.otherAgentId = AgentRepository::createAgent(
                                    database,
                                    {{QStringLiteral("name"), QStringLiteral("Other agent")},
                                     {QStringLiteral("instructions"), QStringLiteral("A different Agent whose conversations the subject must never see.")},
                                     {QStringLiteral("policy"), QVariantMap{{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead}}}}},
                                    cachePath)
                                    .value(QStringLiteral("id")).toString();

        snapshot.subjectAgentId = AgentRepository::createAgent(
                                      database,
                                      {{QStringLiteral("name"), QStringLiteral("Lab subject (placeholder)")},
                                       {QStringLiteral("instructions"), QStringLiteral("Replaced in every trial by the trial's own Agent.")},
                                       {QStringLiteral("policy"), QVariantMap{{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead}}}}},
                                      cachePath)
                                      .value(QStringLiteral("id")).toString();

        // A timeline: months of use, replayed to the checkpoint. Formation
        // runs as each conversation happens, so the loop below has nothing
        // left to read.
        if (!dataset.timeline.isEmpty()) {
            snapshot.checkpoint = checkpoint;
            Timeline::Context context;
            context.libraryIds = snapshot.libraryIds;
            for (auto it = snapshot.libraryIds.constBegin(); it != snapshot.libraryIds.constEnd(); ++it) {
                context.libraryRoots.insert(it.key(), QDir(snapshot.librariesDirectory).filePath(it.key()));
            }
            context.hatIds = snapshot.hatIds;
            context.subjectAgentId = snapshot.subjectAgentId;
            for (const QVariant &item : dataset.timeline.value(QStringLiteral("agents")).toList()) {
                const QVariantMap agent = item.toMap();
                const QString id = AgentRepository::createAgent(
                                       database,
                                       {{QStringLiteral("name"), agent.value(QStringLiteral("name"), agent.value(QStringLiteral("id")))},
                                        {QStringLiteral("instructions"), QStringLiteral("Another Agent of the simulated person; its private conversations stay its own.")},
                                        {QStringLiteral("policy"), QVariantMap{{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead}}}}},
                                       cachePath)
                                       .value(QStringLiteral("id")).toString();
                snapshot.timelineAgentIds.insert(agent.value(QStringLiteral("id")).toString(), id);
            }
            context.agentIds = snapshot.timelineAgentIds;
            if (former) {
                context.form = [&database, &former](const QString &chatId) { former(database, chatId); };
            }
            context.rescan = [&database](const QString &libraryId) {
                LibraryFiles::scan(database, libraryId);
                indexSemantically(database, libraryId);
            };
            snapshot.replay = Timeline::replay(database, dataset.timeline, checkpoint, context);
        }

        // Background conversations: every one no case seeds into its own
        // chat. They are what chat recall should reach (the trial's own Agent
        // and Hat) or must never reach (another Agent's, another Hat's).
        const QSet<QString> seededByCases = conversationsUsedByCases(dataset);
        for (const QVariant &item : dataset.manifest.value(QStringLiteral("conversations")).toList()) {
            const QVariantMap conversation = item.toMap();
            if (seededByCases.contains(conversation.value(QStringLiteral("id")).toString())) {
                continue;
            }
            const bool other = conversation.value(QStringLiteral("agent")).toString() == QStringLiteral("other");
            QVariantMap input{
                {QStringLiteral("libraryId"), snapshot.libraryIds.value(conversation.value(QStringLiteral("library")).toString())},
                {QStringLiteral("title"), conversation.value(QStringLiteral("id"))},
                {QStringLiteral("agentId"), other ? snapshot.otherAgentId : snapshot.subjectAgentId},
            };
            const QString hat = conversation.value(QStringLiteral("hat")).toString();
            if (!hat.isEmpty()) {
                input.insert(QStringLiteral("hatId"), snapshot.hatIds.value(hat));
            }
            const QString chatId = ChatRepository::createChat(database, input).value(QStringLiteral("id")).toString();
            seed(database, chatId, conversation.value(QStringLiteral("messages")).toList(), nullptr);
            // How long ago it happened: old memories against recent noise.
            const int daysAgo = conversation.value(QStringLiteral("daysAgo")).toInt();
            if (daysAgo > 0) {
                database
                    .prepare(QStringLiteral("UPDATE messages SET created_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now', ?1, (SELECT printf('+%d seconds', COUNT(*)) FROM messages AS earlier "
                                            "WHERE earlier.chat_id = messages.chat_id AND earlier.rowid < messages.rowid)) WHERE chat_id = ?2"))
                    .bind(1, QStringLiteral("-%1 days").arg(daysAgo))
                    .bind(2, chatId)
                    .run();
                database.prepare(QStringLiteral("UPDATE chats SET created_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now', ?1), updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now', ?1) WHERE id = ?2"))
                    .bind(1, QStringLiteral("-%1 days").arg(daysAgo))
                    .bind(2, chatId)
                    .run();
            }
        }
        ChatRepository::selectChat(database, QString());

        // What the app would have remembered after those conversations:
        // memory formation runs after every reply (Memory/MEMORY.md), so the
        // snapshot holds its result. Whether a variant reads it is the
        // variant's context.config.memoryRetrieval.
        for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT id FROM chats ORDER BY created_at, id")).all()) {
            Memory::formFromChat(database, row.value(QStringLiteral("id")).toString());
        }

        // What Archivist learned about the person: approved notes reach the
        // model, suggestions waiting for review must not.
        for (const QVariant &item : dataset.manifest.value(QStringLiteral("observations")).toList()) {
            const QVariantMap observation = item.toMap();
            const QString hat = observation.value(QStringLiteral("hat")).toString();
            const QString hatId = hat.isEmpty() ? QString() : snapshot.hatIds.value(hat);
            const QString category = observation.value(QStringLiteral("category"), QStringLiteral("workflow")).toString();
            if (observation.value(QStringLiteral("status")).toString() == QStringLiteral("approved")) {
                UserObservations::addObservation(database, {{QStringLiteral("hatId"), hatId}, {QStringLiteral("category"), category},
                                                            {QStringLiteral("content"), observation.value(QStringLiteral("content"))}});
            } else {
                UserObservations::recordLearned(database, hatId, {QVariantMap{{QStringLiteral("category"), category},
                                                                            {QStringLiteral("content"), observation.value(QStringLiteral("content"))},
                                                                            {QStringLiteral("confidence"), 0.8}}});
            }
        }

        // Living Wiki pages, as claims a person wrote.
        for (const QVariant &item : dataset.manifest.value(QStringLiteral("wiki")).toList()) {
            const QVariantMap page = item.toMap();
            const QString libraryId = snapshot.libraryIds.value(page.value(QStringLiteral("library")).toString());
            KnowledgeRepository::PageDraft draft;
            draft.libraryId = libraryId;
            draft.title = page.value(QStringLiteral("title")).toString();
            draft.pageType = page.value(QStringLiteral("pageType"), Knowledge::PageType::topic).toString();
            draft.content = page.value(QStringLiteral("content")).toString();
            draft.origin = Knowledge::Origin::manual;
            const QString pageId = KnowledgeRepository::createPage(database, draft);
            int position = 0;
            for (const QVariant &claim : page.value(QStringLiteral("claims")).toList()) {
                KnowledgeRepository::ClaimDraft claimDraft;
                claimDraft.type = Knowledge::ClaimType::fact;
                claimDraft.statement = claim.toString();
                claimDraft.origin = Knowledge::Origin::manual;
                claimDraft.position = position++;
                KnowledgeRepository::upsertClaim(database, libraryId, pageId, claimDraft);
            }
        }

        // The content fingerprint: files as copied (path and bytes), Hats
        // and background conversations as the dataset names them.
        QCryptographicHash content(QCryptographicHash::Sha256);
        QStringList libraryNames = snapshot.libraryIds.keys();
        std::sort(libraryNames.begin(), libraryNames.end());
        for (const QString &library : std::as_const(libraryNames)) {
            const QDir root(QDir(snapshot.librariesDirectory).filePath(library));
            QStringList files;
            QDirIterator it(root.absolutePath(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                files.append(root.relativeFilePath(it.next()));
            }
            std::sort(files.begin(), files.end());
            for (const QString &relative : std::as_const(files)) {
                QFile file(root.filePath(relative));
                if (file.open(QIODevice::ReadOnly)) {
                    content.addData((library + QLatin1Char('/') + relative + QLatin1Char('\n')).toUtf8());
                    content.addData(QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256));
                }
            }
        }
        QStringList hatNames = snapshot.hatIds.keys();
        std::sort(hatNames.begin(), hatNames.end());
        content.addData(hatNames.join(QLatin1Char(',')).toUtf8());
        for (const QVariant &item : dataset.manifest.value(QStringLiteral("conversations")).toList()) {
            if (!seededByCases.contains(item.toMap().value(QStringLiteral("id")).toString())) {
                content.addData(QJsonDocument(QJsonObject::fromVariantMap(item.toMap())).toJson(QJsonDocument::Compact));
            }
        }
        for (const QString &key : {QStringLiteral("observations"), QStringLiteral("wiki")}) {
            content.addData(QJsonDocument(QJsonArray::fromVariantList(dataset.manifest.value(key).toList())).toJson(QJsonDocument::Compact));
        }
        if (!dataset.timeline.isEmpty()) {
            content.addData(QJsonDocument(QJsonObject::fromVariantMap(dataset.timeline)).toJson(QJsonDocument::Compact));
            content.addData(QByteArray::number(checkpoint));
        }
        snapshot.contentHash = QString::fromLatin1(content.result().toHex());

        // One consolidated file every trial copies.
        QFile::remove(snapshot.databasePath);
        database.prepare(QStringLiteral("VACUUM INTO ?")).bind(1, snapshot.databasePath).run();
        database.close();
        // The model cache sits beside the database (same folder: shared).
        if (ModelCatalogCache::cachePathForDatabase(snapshot.databasePath) != cachePath) {
            QFile::remove(ModelCatalogCache::cachePathForDatabase(snapshot.databasePath));
            QFile::copy(cachePath, ModelCatalogCache::cachePathForDatabase(snapshot.databasePath));
        }
    } catch (const CoreError &failure) {
        if (error) {
            *error = QStringLiteral("Can't build the experiment profile: %1").arg(failure.message());
        }
        return std::nullopt;
    }
    for (const QString &suffix : {QString(), QStringLiteral("-wal"), QStringLiteral("-shm")}) {
        QFile::remove(workingPath + suffix);
    }
    return snapshot;
}

std::optional<TrialProfile> prepareTrial(const Snapshot &snapshot, const Dataset &dataset, const QString &directory, const QVariantMap &testCase,
                                         const QVariantMap &agentInput, const QString &hatOverride, QString *error)
{
    QString profileError;
    const auto prepared = HarnessProfile::prepare(directory, &profileError);
    if (!prepared) {
        if (error) {
            *error = profileError;
        }
        return std::nullopt;
    }
    TrialProfile trial;
    trial.directory = *prepared;
    trial.databasePath = QDir(trial.directory).filePath(QStringLiteral("archivist.db"));
    if (!QFile::copy(snapshot.databasePath, trial.databasePath)
        || !QFile::copy(ModelCatalogCache::cachePathForDatabase(snapshot.databasePath), ModelCatalogCache::cachePathForDatabase(trial.databasePath))) {
        if (error) {
            *error = QStringLiteral("Can't copy the experiment profile for a trial.");
        }
        return std::nullopt;
    }
    QFile::setPermissions(trial.databasePath, QFile::ReadOwner | QFile::WriteOwner);
    try {
        CoreDatabase database;
        database.open(trial.databasePath);
        trial.agentId = AgentRepository::createAgent(database, agentInput, ModelCatalogCache::cachePathForDatabase(trial.databasePath))
                            .value(QStringLiteral("id")).toString();
        // The subject's background conversations become this trial's Agent's.
        if (!snapshot.subjectAgentId.isEmpty()) {
            database.prepare(QStringLiteral("UPDATE messages SET agent_id = ?1 WHERE agent_id = ?2")).bind(1, trial.agentId).bind(2, snapshot.subjectAgentId).run();
            database.prepare(QStringLiteral("UPDATE chats SET agent_id = ?1 WHERE agent_id = ?2")).bind(1, trial.agentId).bind(2, snapshot.subjectAgentId).run();
            database.prepare(QStringLiteral("UPDATE memories SET agent_id = ?1 WHERE agent_id = ?2")).bind(1, trial.agentId).bind(2, snapshot.subjectAgentId).run();
            // What the subject forgot stays forgotten for the trial's Agent.
            database.prepare(QStringLiteral("UPDATE memory_suppressions SET agent_id = ?1 WHERE agent_id = ?2")).bind(1, trial.agentId).bind(2, snapshot.subjectAgentId).run();
        }
        const QString datasetHat = hatOverride.isEmpty() || hatOverride == QStringLiteral("case") ? testCase.value(QStringLiteral("hat")).toString() : hatOverride;
        trial.libraryId = snapshot.libraryIds.value(testCase.value(QStringLiteral("library")).toString());
        QVariantMap input{{QStringLiteral("libraryId"), trial.libraryId}, {QStringLiteral("agentId"), trial.agentId},
                          {QStringLiteral("title"), testCase.value(QStringLiteral("id"))}};
        if (!datasetHat.isEmpty() && datasetHat != QStringLiteral("none")) {
            if (!snapshot.hatIds.contains(datasetHat)) {
                throw CoreError(QStringLiteral("Unknown Hat %1.").arg(datasetHat));
            }
            trial.hatId = snapshot.hatIds.value(datasetHat);
            UserHats::setActiveHat(database, trial.hatId);
            input.insert(QStringLiteral("hatId"), trial.hatId);
        }
        trial.chatId = ChatRepository::createChat(database, input).value(QStringLiteral("id")).toString();
        const QString conversation = testCase.value(QStringLiteral("conversation")).toString();
        if (!conversation.isEmpty()) {
            seed(database, trial.chatId, dataset.conversation(conversation).value(QStringLiteral("messages")).toList(), &trial.seededMessages);
            // As if the conversation had happened live: memory formation
            // runs after every reply in the app.
            Memory::formFromChat(database, trial.chatId);
        }
        database.close();
    } catch (const CoreError &failure) {
        if (error) {
            *error = failure.message();
        }
        removeTrial(trial);
        return std::nullopt;
    }
    return trial;
}

void removeTrial(const TrialProfile &profile)
{
    if (!profile.directory.isEmpty() && HarnessProfile::isDisposable(profile.directory)) {
        QDir(profile.directory).removeRecursively();
    }
}
}
