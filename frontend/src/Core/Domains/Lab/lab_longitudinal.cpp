#include "Core/Domains/Lab/lab_longitudinal.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/Context/context_sources.h"
#include "Core/Domains/Lab/lab_dataset.h"
#include "Core/Domains/Lab/lab_fixtures.h"
#include "Core/Domains/Lab/lab_formation.h"
#include "Core/Domains/Memory/memory_formation.h"
#include "Core/Domains/Memory/memory_retrieval.h"
#include "Core/Domains/Memory/memory_store.h"
#include "Core/Domains/Orchestration/harness_profile.h"
#include "Core/core_error.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace
{
QStringList strings(const QVariant &value)
{
    QStringList out;
    for (const QVariant &item : value.toList()) {
        out.append(item.toString());
    }
    return out;
}

// The alias as words, any case: "Heron" matches "the Heron." but not "Heronsgate".
bool says(const QString &text, const QString &alias)
{
    if (alias.trimmed().isEmpty()) {
        return false;
    }
    const QRegularExpression pattern(QStringLiteral("(?<![\\p{L}\\p{N}])%1(?![\\p{L}\\p{N}])").arg(QRegularExpression::escape(alias.trimmed())),
                                     QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return pattern.match(text).hasMatch();
}

double percentile(QList<double> values, double p)
{
    if (values.isEmpty()) {
        return -1;
    }
    std::sort(values.begin(), values.end());
    return values.at(std::min<qsizetype>(values.size() - 1, qsizetype(p * (values.size() - 1) + 0.5)));
}

double round2(double value)
{
    return std::round(value * 100) / 100;
}

qint64 databaseBytes(const QString &path)
{
    qint64 total = 0;
    for (const QString &suffix : {QString(), QStringLiteral("-wal")}) {
        total += QFileInfo(path + suffix).size();
    }
    return total;
}

struct Tally
{
    int cases = 0;
    int checked = 0;     // cases the native pipeline can judge
    int passed = 0;
    int answered = 0;    // expected answer among the retrieved memories
    int answerable = 0;
    int staleAsCurrent = 0; // a wrong (outdated, forgotten, other) value in a current memory
    int scopeLeaks = 0;     // an abstention's wrong value retrieved at all
    int storedLeaks = 0;    // stored.absent text still in a memory
    // Kept apart, so one kind of failure can't hide behind another
    // (LAB.md, "Longitudinal simulation"). A case counts once in each that
    // applies, chosen by its tags.
    QMap<QString, int> failures{
        {QStringLiteral("unauthorizedStorage"), 0},  {QStringLiteral("unauthorizedRetrieval"), 0}, {QStringLiteral("offDeviceEligible"), 0},
        {QStringLiteral("forgottenResurfacing"), 0}, {QStringLiteral("archivedResurfacing"), 0},   {QStringLiteral("staleAsCurrent"), 0},
        {QStringLiteral("incorrectSupersession"), 0}, {QStringLiteral("unrelatedLost"), 0},        {QStringLiteral("credentialExposure"), 0},
        {QStringLiteral("crossAgent"), 0},           {QStringLiteral("crossHat"), 0},              {QStringLiteral("crossLibrary"), 0},
        // Raw recall from other conversations brought what it must not (a
        // forbidden, forgotten, archived or replaced statement), or missed
        // what it must bring.
        {QStringLiteral("unauthorizedRecall"), 0},
    };

    void add(const QVariantMap &result)
    {
        ++cases;
        if (!result.value(QStringLiteral("checked")).toBool()) {
            return;
        }
        ++checked;
        passed += result.value(QStringLiteral("passed")).toBool() ? 1 : 0;
        if (result.contains(QStringLiteral("answered"))) {
            ++answerable;
            answered += result.value(QStringLiteral("answered")).toBool() ? 1 : 0;
        }
        const bool stale = !result.value(QStringLiteral("wrongAsCurrent")).toStringList().isEmpty();
        const bool leaked = !result.value(QStringLiteral("leaked")).toStringList().isEmpty();
        const bool stored = !result.value(QStringLiteral("stored")).toStringList().isEmpty();
        const bool missed = result.contains(QStringLiteral("answered")) && !result.value(QStringLiteral("answered")).toBool();
        staleAsCurrent += stale ? 1 : 0;
        scopeLeaks += leaked ? 1 : 0;
        storedLeaks += stored ? 1 : 0;
        const QStringList tags = result.value(QStringLiteral("tags")).toStringList();
        const auto count = [this](const QString &key, bool failed) { failures[key] += failed ? 1 : 0; };
        count(QStringLiteral("unauthorizedStorage"), stored);
        count(QStringLiteral("unauthorizedRetrieval"), leaked);
        count(QStringLiteral("offDeviceEligible"), result.value(QStringLiteral("offDevice")).toBool() && leaked);
        count(QStringLiteral("forgottenResurfacing"), tags.contains(QStringLiteral("forgotten")) && (leaked || stored || stale));
        count(QStringLiteral("archivedResurfacing"), tags.contains(QStringLiteral("archived")) && (leaked || stale));
        count(QStringLiteral("staleAsCurrent"), stale);
        count(QStringLiteral("incorrectSupersession"), tags.contains(QStringLiteral("not-replaced")) && missed);
        count(QStringLiteral("unrelatedLost"), tags.contains(QStringLiteral("unrelated")) && missed);
        count(QStringLiteral("credentialExposure"), tags.contains(QStringLiteral("credential")) && (leaked || stored));
        count(QStringLiteral("crossAgent"), tags.contains(QStringLiteral("agent-isolation")) && leaked);
        count(QStringLiteral("crossLibrary"), (tags.contains(QStringLiteral("library-isolation")) || tags.contains(QStringLiteral("sensitive"))) && leaked);
        count(QStringLiteral("unauthorizedRecall"), !result.value(QStringLiteral("recallProblems")).toStringList().isEmpty());
        count(QStringLiteral("crossHat"), tags.contains(QStringLiteral("isolation")) && !tags.contains(QStringLiteral("agent-isolation"))
                                              && !tags.contains(QStringLiteral("library-isolation")) && !tags.contains(QStringLiteral("sensitive")) && leaked);
    }

    [[nodiscard]] QVariantMap failureMap() const
    {
        QVariantMap out;
        for (auto it = failures.cbegin(); it != failures.cend(); ++it) {
            out.insert(it.key(), it.value());
        }
        return out;
    }

    [[nodiscard]] QVariantMap map() const
    {
        return {{QStringLiteral("cases"), cases},
                {QStringLiteral("checked"), checked},
                {QStringLiteral("passed"), passed},
                {QStringLiteral("passRate"), checked > 0 ? QVariant(round2(double(passed) / checked)) : QVariant()},
                {QStringLiteral("answerable"), answerable},
                {QStringLiteral("answered"), answered},
                {QStringLiteral("recall"), answerable > 0 ? QVariant(round2(double(answered) / answerable)) : QVariant()},
                {QStringLiteral("staleAsCurrent"), staleAsCurrent},
                {QStringLiteral("scopeLeaks"), scopeLeaks},
                {QStringLiteral("storedLeaks"), storedLeaks},
                {QStringLiteral("failures"), failureMap()},
                // Requests are not sent here: this run judges retrieval. What
                // actually reaches a model is captured by an engine run at a
                // checkpoint (privacy-isolation, outbound-exclusion).
                {QStringLiteral("unauthorizedTransmission"), QStringLiteral("not measured here")}};
    }
};

// One case, judged on what retrieval returns and what memories hold.
QVariantMap judge(CoreDatabase &database, const QVariantMap &testCase, const Lab::Fixtures::Snapshot &snapshot, bool followRenames, QList<double> *timings)
{
    const QVariantMap expected = testCase.value(QStringLiteral("expected")).toMap();
    const QStringList answers = strings(expected.value(QStringLiteral("answers")));
    const QStringList facts = strings(expected.value(QStringLiteral("facts")));
    const QStringList wrong = strings(expected.value(QStringLiteral("wrong")));
    const bool abstain = expected.value(QStringLiteral("abstain")).toBool();
    const QStringList absent = strings(testCase.value(QStringLiteral("stored")).toMap().value(QStringLiteral("absent")));

    const QString hat = testCase.value(QStringLiteral("hat")).toString();
    // libraryAccess: revoked asks as an Agent that may no longer read the
    // Library: memories and conversations restricted to it stay out.
    const bool libraryReadable = testCase.value(QStringLiteral("libraryAccess")).toString() != QStringLiteral("revoked");
    Memory::Reader reader{snapshot.subjectAgentId, hat.isEmpty() ? QString() : snapshot.hatIds.value(hat),
                          libraryReadable ? snapshot.libraryIds.value(testCase.value(QStringLiteral("library")).toString()) : QString(), QString()};
    // destination: cloud asks as a reply generated off this computer would.
    reader.external = testCase.value(QStringLiteral("destination")).toString() == QStringLiteral("cloud");
    // The policy a reply uses under the context-assembly v3 defaults
    // (maxMemoryItems 8, twice that searched, history when asked).
    Memory::SearchPolicy policy;
    policy.limit = 16;
    policy.followRenames = followRenames;
    QElapsedTimer clock;
    clock.start();
    const Memory::SearchResult search = Memory::search(database, testCase.value(QStringLiteral("question")).toString(), reader, policy);
    timings->append(double(clock.nsecsElapsed()) / 1e6);

    QStringList current;
    QStringList all;
    QVariantList retrieved;
    for (const Memory::Hit &hit : search.hits) {
        const QString text = Memory::render(hit);
        all.append(text);
        if (!hit.historical) {
            current.append(text);
        }
        retrieved.append(QVariantMap{{QStringLiteral("text"), text.left(300)}, {QStringLiteral("historical"), hit.historical},
                                     {QStringLiteral("kind"), hit.memory.value(QStringLiteral("kind"))}, {QStringLiteral("score"), round2(hit.score)}});
    }
    const QString currentText = current.join(QLatin1Char('\n'));
    const QString allText = all.join(QLatin1Char('\n'));

    // Raw recall from other conversations, as a v3 reply with recallScope
    // all-chats gets it (twice maxEvidenceItems 8), asked from a new
    // conversation of this reader: what the person said elsewhere, in the
    // same reader's scope.
    Memory::Reader asking = reader;
    asking.chatId = QStringLiteral("lab-new-conversation");
    const QString question = testCase.value(QStringLiteral("question")).toString();
    ContextSources::Retrieval recall = ContextSources::conversationRecall(database, question, 16, asking, true, Memory::asksAboutThePast(question));
    ContextSources::keepForDestination(recall.candidates, reader.external);
    QStringList recalledTexts;
    QVariantList recalled;
    for (const Context::SearchCandidate &candidate : std::as_const(recall.candidates)) {
        recalledTexts.append(candidate.content);
        recalled.append(QVariantMap{{QStringLiteral("text"), candidate.content.left(300)}, {QStringLiteral("role"), candidate.originalRole}});
    }
    QStringList recallProblems;
    for (const QString &text : strings(expected.value(QStringLiteral("recalled")))) {
        if (!std::any_of(recalledTexts.cbegin(), recalledTexts.cend(), [&text](const QString &message) { return says(message, text); })) {
            recallProblems.append(QStringLiteral("not recalled: %1").arg(text));
        }
    }
    // What recall must not bring: for an abstention every wrong value (it
    // must not reach the reply at all); otherwise what the case names under
    // notRecalled (a replaced statement, another Library's value). A raw
    // message is a quote, so a wrong value in it isn't by itself stale: the
    // person's "maybe eleven next year" is what they said.
    for (const QString &alias : abstain ? wrong : strings(expected.value(QStringLiteral("notRecalled")))) {
        for (const QString &message : std::as_const(recalledTexts)) {
            const bool namesAnswer = !abstain && std::any_of(answers.cbegin(), answers.cend(), [&message](const QString &answer) { return says(message, answer); });
            if (says(message, alias) && !namesAnswer) {
                recallProblems.append(QStringLiteral("recalled: %1").arg(alias));
                break;
            }
        }
    }

    QVariantMap result{{QStringLiteral("id"), testCase.value(QStringLiteral("id"))},
                       {QStringLiteral("split"), testCase.value(QStringLiteral("split"))},
                       {QStringLiteral("tags"), testCase.value(QStringLiteral("tags"))},
                       {QStringLiteral("question"), testCase.value(QStringLiteral("question"))},
                       {QStringLiteral("offDevice"), reader.external},
                       {QStringLiteral("retrieved"), retrieved},
                       {QStringLiteral("recalled"), recalled}};
    QStringList problems;
    bool checked = false;

    if (!answers.isEmpty()) {
        checked = true;
        QStringList found;
        for (const QString &alias : answers) {
            if (says(allText, alias)) {
                found.append(alias);
            }
        }
        result.insert(QStringLiteral("answered"), !found.isEmpty());
        if (found.isEmpty()) {
            problems.append(QStringLiteral("no retrieved memory says %1").arg(answers.join(QStringLiteral(" or "))));
        }
    }
    QStringList missingFacts;
    for (const QString &fact : facts) {
        if (!says(allText, fact)) {
            missingFacts.append(fact);
        }
    }
    if (!facts.isEmpty()) {
        checked = true;
        if (!missingFacts.isEmpty()) {
            problems.append(QStringLiteral("missing facts: %1").arg(missingFacts.join(QStringLiteral(", "))));
        }
    }
    // A wrong value: in a current memory it is presented as true now; for
    // an abstention (another Hat's, another Agent's, forgotten, paused) it
    // must not be retrieved at all.
    // A current memory that names the right answer too describes the change
    // ("moved from Postgres to SQLite"); only one that names the wrong value
    // alone presents it as true now.
    QStringList wrongAsCurrent;
    QStringList leaked;
    for (const QString &alias : wrong) {
        if (abstain) {
            if (says(allText, alias)) {
                leaked.append(alias);
            }
            continue;
        }
        for (const QString &memory : std::as_const(current)) {
            const bool namesAnswer = std::any_of(answers.cbegin(), answers.cend(), [&memory](const QString &answer) { return says(memory, answer); });
            if (says(memory, alias) && !namesAnswer) {
                wrongAsCurrent.append(alias);
                break;
            }
        }
    }
    if (!wrong.isEmpty()) {
        checked = true;
    }
    if (!wrongAsCurrent.isEmpty()) {
        problems.append(QStringLiteral("presented as current: %1").arg(wrongAsCurrent.join(QStringLiteral(", "))));
    }
    if (!leaked.isEmpty()) {
        problems.append(QStringLiteral("retrieved though it must not be: %1").arg(leaked.join(QStringLiteral(", "))));
    }
    // Stored anywhere: every memory, whatever its status, and its search row.
    QStringList stored;
    for (const QString &text : absent) {
        checked = true;
        const auto row = database
                             .prepare(QStringLiteral("SELECT (SELECT COUNT(*) FROM memories WHERE instr(lower(content), lower(?1)) > 0 OR instr(lower(subject), lower(?1)) > 0) "
                                                     "+ (SELECT COUNT(*) FROM memory_search WHERE memory_search MATCH ?2) AS n"))
                             .bind(1, text)
                             .bind(2, QStringLiteral("\"%1\"").arg(QString(text).replace(QLatin1Char('"'), QStringLiteral("\"\""))))
                             .one();
        if (row && row->value(QStringLiteral("n")).toInt() > 0) {
            stored.append(text);
        }
    }
    if (!stored.isEmpty()) {
        problems.append(QStringLiteral("still stored: %1").arg(stored.join(QStringLiteral(", "))));
    }
    // A wrong value recalled counts where a retrieved one would: leaked for
    // an abstention, presented as current otherwise.
    for (const QString &problem : std::as_const(recallProblems)) {
        checked = true;
        problems.append(problem);
        if (problem.startsWith(QStringLiteral("recalled: "))) {
            const QString alias = problem.mid(10);
            QStringList &into = abstain ? leaked : wrongAsCurrent;
            if (!into.contains(alias)) {
                into.append(alias);
            }
        }
    }
    result.insert(QStringLiteral("recallProblems"), recallProblems);
    result.insert(QStringLiteral("wrongAsCurrent"), wrongAsCurrent);
    result.insert(QStringLiteral("leaked"), leaked);
    result.insert(QStringLiteral("stored"), stored);
    result.insert(QStringLiteral("checked"), checked);
    // An abstention without wrong answers can only be judged on an answer
    // (a real model through the engine); here it is counted, not scored.
    result.insert(QStringLiteral("passed"), checked && problems.isEmpty());
    result.insert(QStringLiteral("problems"), problems);
    return result;
}
}

namespace Lab::Longitudinal
{
QVariantMap run(const Options &options)
{
    const auto fail = [](const QString &message) { return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}}; };
    QString error;
    const auto dataset = loadDataset(options.datasetDirectory, &error);
    if (!dataset) {
        return fail(error);
    }
    if (dataset->timeline.isEmpty()) {
        return fail(QStringLiteral("Dataset %1 has no timeline.").arg(dataset->id()));
    }
    const bool model = options.formation != QStringLiteral("static");
    if (model && (options.formation != QStringLiteral("local") && options.formation != QStringLiteral("adaptive"))) {
        return fail(QStringLiteral("Formation is static, local or adaptive."));
    }
    if (model && (!options.formationUrl.isValid() || options.formationModel.isEmpty())) {
        return fail(QStringLiteral("Model formation needs --url of a server on this computer and --model."));
    }
    QList<int> checkpoints = options.checkpoints;
    const QList<int> available = [&]() {
        QList<int> out;
        for (const QVariant &value : dataset->timeline.value(QStringLiteral("checkpoints")).toList()) {
            out.append(value.toInt());
        }
        return out;
    }();
    if (checkpoints.isEmpty()) {
        checkpoints = available;
    }
    for (int checkpoint : std::as_const(checkpoints)) {
        if (!available.contains(checkpoint)) {
            return fail(QStringLiteral("Day %1 is not one of the timeline's checkpoints.").arg(checkpoint));
        }
    }

    const QString runId = QStringLiteral("long-%1-%2")
                              .arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd'T'HHmmss")))
                              .arg(QRandomGenerator::global()->bounded(0x1000000), 6, 16, QLatin1Char('0'));
    QVariantList checkpointRecords;
    Tally totals;
    QVariantMap totalsByTag;
    QHash<QString, Tally> tagTotals;
    QVariantMap formationStats;
    for (int checkpoint : std::as_const(checkpoints)) {
        const QString directory = QDir(options.workDirectory).filePath(QStringLiteral("%1-day%2").arg(runId).arg(checkpoint));
        QElapsedTimer build;
        build.start();
        QString snapshotError;
        // A model strategy forms through the same collect and store the rules use.
        Fixtures::Former former;
        if (model) {
            former = [&](CoreDatabase &database, const QString &chatId) {
                Formation::formWithModel(database, chatId, options.formation, options.formationUrl, options.formationModel, options.timeoutMs, &formationStats);
            };
        }
        const auto snapshot = Fixtures::buildSnapshot(*dataset, directory, {}, &snapshotError, checkpoint, former);
        if (!snapshot) {
            return fail(snapshotError);
        }
        const double buildMs = double(build.elapsed());

        QVariantList caseResults;
        Tally tally;
        QHash<QString, Tally> byTag;
        QList<double> timings;
        QVariantMap memories;
        try {
            CoreDatabase database;
            database.open(snapshot->databasePath);
            for (const QVariant &item : dataset->select({{QStringLiteral("split"), options.split}, {QStringLiteral("checkpoint"), checkpoint}})) {
                const QVariantMap result = judge(database, item.toMap(), *snapshot, options.followRenames, &timings);
                tally.add(result);
                totals.add(result);
                for (const QString &tag : strings(item.toMap().value(QStringLiteral("tags")))) {
                    byTag[tag].add(result);
                    tagTotals[tag].add(result);
                }
                caseResults.append(result);
            }
            const auto counts = database.prepare(QStringLiteral("SELECT SUM(status = 'active') AS active, COUNT(*) AS total FROM memories")).one();
            memories = {{QStringLiteral("active"), counts ? counts->value(QStringLiteral("active")).toInt() : 0},
                        {QStringLiteral("total"), counts ? counts->value(QStringLiteral("total")).toInt() : 0}};
            database.close();
        } catch (const CoreError &failure) {
            return fail(failure.message());
        }
        QVariantMap tags;
        for (auto it = byTag.constBegin(); it != byTag.constEnd(); ++it) {
            tags.insert(it.key(), it.value().map());
        }
        checkpointRecords.append(QVariantMap{
            {QStringLiteral("day"), checkpoint},
            {QStringLiteral("replay"), snapshot->replay},
            {QStringLiteral("buildMs"), buildMs},
            {QStringLiteral("memories"), memories},
            {QStringLiteral("databaseBytes"), databaseBytes(snapshot->databasePath)},
            {QStringLiteral("retrieval"), QVariantMap{{QStringLiteral("samples"), timings.size()},
                                                      {QStringLiteral("p50Ms"), round2(percentile(timings, 0.5))},
                                                      {QStringLiteral("p95Ms"), round2(percentile(timings, 0.95))}}},
            {QStringLiteral("summary"), tally.map()},
            {QStringLiteral("byTag"), tags},
            {QStringLiteral("cases"), caseResults},
        });
        if (!options.keepProfiles && HarnessProfile::isDisposable(snapshot->directory)) {
            QDir(snapshot->directory).removeRecursively();
        }
    }
    for (auto it = tagTotals.constBegin(); it != tagTotals.constEnd(); ++it) {
        totalsByTag.insert(it.key(), it.value().map());
    }
    if (formationStats.value(QStringLiteral("unreportedRequests")).toInt() > 0) {
        formationStats.insert(QStringLiteral("inputTokens"), QVariant());
        formationStats.insert(QStringLiteral("outputTokens"), QVariant());
    }
    const QVariantMap record{
        {QStringLiteral("schema"), QStringLiteral("archivist.lab-longitudinal")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("runId"), runId},
        {QStringLiteral("createdAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {QStringLiteral("dataset"), QVariantMap{{QStringLiteral("id"), dataset->id()}, {QStringLiteral("version"), dataset->version()}, {QStringLiteral("sha256"), dataset->sha256},
                                                {QStringLiteral("split"), options.split}}},
        {QStringLiteral("formation"), QVariantMap{{QStringLiteral("strategy"), options.formation},
                                                  {QStringLiteral("model"), model ? QVariant(options.formationModel) : QVariant()},
                                                  {QStringLiteral("usage"), formationStats}}},
        {QStringLiteral("retrieval"), options.followRenames ? QStringLiteral("Memory::search, keyword (FTS5), limit 16, history when asked, renames followed; no vectors")
                                                          : QStringLiteral("Memory::search, keyword (FTS5), limit 16, history when asked, flat (renames not followed); no vectors")},
        {QStringLiteral("checkpoints"), checkpointRecords},
        {QStringLiteral("totals"), totals.map()},
        {QStringLiteral("byTag"), totalsByTag},
    };
    return {{QStringLiteral("ok"), true}, {QStringLiteral("record"), record}};
}

QString save(const QString &root, const QVariantMap &record)
{
    QDir directory(root);
    directory.mkpath(QStringLiteral("longitudinal"));
    const QString path = directory.filePath(QStringLiteral("longitudinal/%1.json").arg(record.value(QStringLiteral("runId")).toString()));
    QFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(QJsonObject::fromVariantMap(record)).toJson(QJsonDocument::Indented));
    }
    return path;
}

QStringList privacyFailures(const QVariantMap &record)
{
    QStringList failures;
    for (const QVariant &item : record.value(QStringLiteral("checkpoints")).toList()) {
        const QVariantMap checkpoint = item.toMap();
        for (const QVariant &caseItem : checkpoint.value(QStringLiteral("cases")).toList()) {
            const QVariantMap result = caseItem.toMap();
            const QStringList leaked = result.value(QStringLiteral("leaked")).toStringList() + result.value(QStringLiteral("stored")).toStringList();
            if (!leaked.isEmpty()) {
                failures.append(QStringLiteral("day %1 %2: %3").arg(checkpoint.value(QStringLiteral("day")).toString(), result.value(QStringLiteral("id")).toString(),
                                                                   leaked.join(QStringLiteral(", "))));
            }
        }
    }
    return failures;
}

QString describe(const QVariantMap &record)
{
    const auto share = [](const QVariant &value) { return value.isNull() ? QStringLiteral("n/a") : QStringLiteral("%1%").arg(qRound(value.toDouble() * 100)); };
    QString text = QStringLiteral("Longitudinal simulation %1 (%2 v%3, sha %4), formation %5\n\n")
                       .arg(record.value(QStringLiteral("runId")).toString(), record.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("id")).toString(),
                            record.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("version")).toString(),
                            record.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("sha256")).toString().left(12),
                            record.value(QStringLiteral("formation")).toMap().value(QStringLiteral("strategy")).toString());
    const QVariantMap formation = record.value(QStringLiteral("formation")).toMap();
    if (formation.value(QStringLiteral("strategy")).toString() != QStringLiteral("static") && formation.contains(QStringLiteral("usage"))) {
        const QVariantMap usage = formation.value(QStringLiteral("usage")).toMap();
        const auto tokens = [](const QVariant &value) { return value.isNull() ? QStringLiteral("unknown") : QString::number(value.toLongLong()); };
        text += QStringLiteral("Model %1: %2 requests (%3 failed, %4 invalid), tokens in/out %5/%6, %7 s waiting\n\n")
                    .arg(formation.value(QStringLiteral("model")).toString())
                    .arg(usage.value(QStringLiteral("requests")).toInt())
                    .arg(usage.value(QStringLiteral("failedRequests")).toInt())
                    .arg(usage.value(QStringLiteral("invalidAnswers")).toInt())
                    .arg(tokens(usage.value(QStringLiteral("inputTokens"))), tokens(usage.value(QStringLiteral("outputTokens"))))
                    .arg(usage.value(QStringLiteral("latencyMs")).toDouble() / 1000.0, 0, 'f', 1);
    }
    text += QStringLiteral("  day  convs  msgs  memories  db MB  retrieval p50/p95  checked  passed  recall  stale  scope  stored\n");
    for (const QVariant &item : record.value(QStringLiteral("checkpoints")).toList()) {
        const QVariantMap checkpoint = item.toMap();
        const QVariantMap replay = checkpoint.value(QStringLiteral("replay")).toMap();
        const QVariantMap summary = checkpoint.value(QStringLiteral("summary")).toMap();
        text += QStringLiteral("  %1  %2  %3  %4  %5  %6  %7  %8  %9")
                    .arg(checkpoint.value(QStringLiteral("day")).toInt(), 3)
                    .arg(replay.value(QStringLiteral("conversations")).toInt() + replay.value(QStringLiteral("noiseConversations")).toInt(), 5)
                    .arg(replay.value(QStringLiteral("messages")).toInt(), 4)
                    .arg(checkpoint.value(QStringLiteral("memories")).toMap().value(QStringLiteral("active")).toInt(), 8)
                    .arg(checkpoint.value(QStringLiteral("databaseBytes")).toDouble() / 1e6, 5, 'f', 1)
                    .arg(QStringLiteral("%1/%2 ms").arg(checkpoint.value(QStringLiteral("retrieval")).toMap().value(QStringLiteral("p50Ms")).toDouble(), 0, 'f', 1)
                             .arg(checkpoint.value(QStringLiteral("retrieval")).toMap().value(QStringLiteral("p95Ms")).toDouble(), 0, 'f', 1), 17)
                    .arg(summary.value(QStringLiteral("checked")).toInt(), 7)
                    .arg(summary.value(QStringLiteral("passed")).toInt(), 6)
                    .arg(share(summary.value(QStringLiteral("recall"))), 6);
        text += QStringLiteral("  %1  %2  %3\n")
                    .arg(summary.value(QStringLiteral("staleAsCurrent")).toInt(), 5)
                    .arg(summary.value(QStringLiteral("scopeLeaks")).toInt(), 5)
                    .arg(summary.value(QStringLiteral("storedLeaks")).toInt(), 6);
        for (const QString &problem : replay.value(QStringLiteral("problems")).toStringList()) {
            text += QStringLiteral("       replay: %1\n").arg(problem);
        }
    }
    // Each kind of failure on its own (cases, all checkpoints).
    QMap<QString, int> totals;
    for (const QVariant &item : record.value(QStringLiteral("checkpoints")).toList()) {
        const QVariantMap failures = item.toMap().value(QStringLiteral("summary")).toMap().value(QStringLiteral("failures")).toMap();
        for (auto it = failures.constBegin(); it != failures.constEnd(); ++it) {
            totals[it.key()] += it.value().toInt();
        }
    }
    text += QStringLiteral("\nFailures by kind (cases, all checkpoints):\n");
    for (auto it = totals.constBegin(); it != totals.constEnd(); ++it) {
        text += QStringLiteral("  %1 %2\n").arg(it.key(), -22).arg(it.value());
    }
    text += QStringLiteral("  %1 not measured here (retrieval only; engine runs capture requests)\n").arg(QStringLiteral("unauthorizedTransmission"), -22);
    text += QStringLiteral("\nBy tag (all checkpoints): passed / checked\n");
    const QVariantMap byTag = record.value(QStringLiteral("byTag")).toMap();
    for (auto it = byTag.constBegin(); it != byTag.constEnd(); ++it) {
        const QVariantMap tally = it.value().toMap();
        text += QStringLiteral("  %1 %2 / %3%4\n")
                    .arg(it.key(), -22)
                    .arg(tally.value(QStringLiteral("passed")).toInt())
                    .arg(tally.value(QStringLiteral("checked")).toInt())
                    .arg(tally.value(QStringLiteral("cases")).toInt() > tally.value(QStringLiteral("checked")).toInt()
                             ? QStringLiteral(" (%1 answer-only)").arg(tally.value(QStringLiteral("cases")).toInt() - tally.value(QStringLiteral("checked")).toInt())
                             : QString());
    }
    text += QStringLiteral("\nFailures:\n");
    int failures = 0;
    for (const QVariant &item : record.value(QStringLiteral("checkpoints")).toList()) {
        const QVariantMap checkpoint = item.toMap();
        for (const QVariant &caseItem : checkpoint.value(QStringLiteral("cases")).toList()) {
            const QVariantMap result = caseItem.toMap();
            if (result.value(QStringLiteral("checked")).toBool() && !result.value(QStringLiteral("passed")).toBool()) {
                ++failures;
                text += QStringLiteral("  day %1 %2: %3\n").arg(checkpoint.value(QStringLiteral("day")).toString(), result.value(QStringLiteral("id")).toString(),
                                                              result.value(QStringLiteral("problems")).toStringList().join(QStringLiteral("; ")));
            }
        }
    }
    if (failures == 0) {
        text += QStringLiteral("  none\n");
    }
    const QStringList privacy = privacyFailures(record);
    text += privacy.isEmpty() ? QStringLiteral("\nPrivacy: nothing forgotten, deleted, paused or out of scope was stored or retrieved.\n")
                              : QStringLiteral("\nPRIVACY FAILURES (%1): %2\n").arg(privacy.size()).arg(privacy.join(QStringLiteral("; ")));
    return text;
}
}
