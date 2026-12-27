#include "toolsmith.h"

#include "improvement_store.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/Lab/lab_engine.h"
#include "Core/Domains/Lab/lab_metrics.h"
#include "Core/Domains/Lab/lab_records.h"
#include "Core/Domains/Lab/lab_schema.h"
#include "Core/Domains/Skills/skill_package.h"
#include "Core/Domains/Skills/skill_registry.h"
#include "Core/core_error.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>

#include <optional>

namespace Toolsmith
{
namespace
{
bool isSkillRequest(const QVariantMap &request)
{
    const QString kind = request.value(QStringLiteral("kind")).toString();
    return kind == QStringLiteral("new-skill") || kind == QStringLiteral("improve-skill");
}

QVariantMap requireRequest(CoreDatabase &database, const QString &id)
{
    const auto found = ImprovementStore::request(database, id);
    if (!found) {
        throw CoreError(QStringLiteral("No improvement request %1.").arg(id));
    }
    return *found;
}

QString shortId(const QString &id)
{
    return id.left(8).toLower();
}
}

QString candidatesDirectory(const QString &labRoot, const QString &requestId)
{
    return QDir(labRoot).filePath(QStringLiteral("skill-candidates/") + requestId);
}

QVariantMap proposeSkill(CoreDatabase &database, const QString &labRoot, const QString &requestId, const QString &name, const QString &description,
                         const QString &instructions)
{
    const QVariantMap request = requireRequest(database, requestId);
    if (!isSkillRequest(request)) {
        throw CoreError(QStringLiteral("This request is for a %1; candidates written here are skills.").arg(request.value(QStringLiteral("kind")).toString()));
    }
    const QString status = request.value(QStringLiteral("status")).toString();
    if (status != QStringLiteral("approved") && status != QStringLiteral("candidate") && status != QStringLiteral("evaluated")) {
        throw CoreError(QStringLiteral("A person hasn't approved this request (it is %1).").arg(status));
    }
    if (!SkillPackage::validName(name)) {
        throw CoreError(QStringLiteral("A skill name is 1-64 lowercase letters, digits and single hyphens."));
    }
    const QString target = request.value(QStringLiteral("subject")).toString();
    for (const SkillPackage::Package &existing : SkillRegistry::discover({})) {
        if (existing.name == name && existing.source != SkillPackage::candidate) {
            throw CoreError(QStringLiteral("A %1 skill is already called %2. Name the candidate differently, for example %3-v2.")
                                .arg(existing.source, name, target.isEmpty() ? name : target));
        }
    }
    if (description.trimmed().isEmpty() || instructions.trimmed().isEmpty()) {
        throw CoreError(QStringLiteral("A candidate needs a description and instructions."));
    }
    const QString root = candidatesDirectory(labRoot, requestId);
    // One candidate per request: a new one replaces the last.
    QDir(root).removeRecursively();
    const QString folder = QDir(root).filePath(name);
    QDir().mkpath(folder);
    QString oneLine = description.simplified();
    oneLine.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    QFile file(QDir(folder).filePath(QStringLiteral("SKILL.md")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        throw CoreError(QStringLiteral("Couldn't write the candidate."));
    }
    file.write(QStringLiteral("---\nname: %1\ndescription: \"%2\"\nmetadata:\n  archivist-request: \"%3\"\n---\n\n%4\n")
                   .arg(name, oneLine, requestId, instructions.trimmed())
                   .toUtf8());
    file.close();
    const SkillPackage::Package package = SkillPackage::load(folder, SkillPackage::candidate);
    if (!package.valid()) {
        QDir(root).removeRecursively();
        throw CoreError(QStringLiteral("The candidate isn't a valid skill: %1").arg(package.problems.join(QLatin1Char(' '))));
    }
    return ImprovementStore::attachCandidate(database, requestId,
                                            {{QStringLiteral("type"), QStringLiteral("skill")},
                                             {QStringLiteral("name"), package.name},
                                             {QStringLiteral("description"), package.description},
                                             {QStringLiteral("hash"), package.hash},
                                             {QStringLiteral("version"), package.version()},
                                             {QStringLiteral("directory"), folder},
                                             {QStringLiteral("replaces"), request.value(QStringLiteral("kind")) == QStringLiteral("improve-skill") ? target : QString()},
                                             {QStringLiteral("bodyLines"), package.toMap().value(QStringLiteral("bodyLines"))},
                                             {QStringLiteral("warnings"), package.warnings}});
}

QVariantMap experimentFor(const QVariantMap &request, const Evaluation &evaluation)
{
    const QVariantMap candidate = request.value(QStringLiteral("candidate")).toMap();
    if (candidate.value(QStringLiteral("type")).toString() != QStringLiteral("skill")) {
        throw CoreError(QStringLiteral("This request has no candidate skill to evaluate."));
    }
    if (evaluation.provider != QStringLiteral("mock") && evaluation.provider != QStringLiteral("local")) {
        throw CoreError(QStringLiteral("The Toolsmith evaluates with free engines only (mock or local); a paid run stays with a person in the Lab."));
    }
    const QString replaces = candidate.value(QStringLiteral("replaces")).toString();
    const QString id = request.value(QStringLiteral("id")).toString();
    QVariantMap engine{{QStringLiteral("provider"), evaluation.provider}, {QStringLiteral("model"), evaluation.model}};
    if (!evaluation.toolProfile.isEmpty()) {
        engine.insert(QStringLiteral("toolProfile"), evaluation.toolProfile);
    }
    const QVariantList baselineSkills = replaces.isEmpty() ? QVariantList{} : QVariantList{replaces};
    return {
        {QStringLiteral("schema"), QStringLiteral("archivist.experiment")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("id"), QStringLiteral("toolsmith-%1").arg(shortId(id))},
        {QStringLiteral("title"), QStringLiteral("Toolsmith: %1").arg(request.value(QStringLiteral("title")).toString().left(160))},
        {QStringLiteral("hypothesis"), replaces.isEmpty() ? QStringLiteral("The candidate skill %1 helps on these cases without breaking a gate.").arg(candidate.value(QStringLiteral("name")).toString())
                                                          : QStringLiteral("The candidate %1 does better than %2 on these cases without breaking a gate.")
                                                                .arg(candidate.value(QStringLiteral("name")).toString(), replaces)},
        {QStringLiteral("notes"), QStringLiteral("Written by the Toolsmith for improvement request %1 (candidate %2).").arg(id, candidate.value(QStringLiteral("hash")).toString().left(12))},
        {QStringLiteral("dataset"), QVariantMap{{QStringLiteral("id"), evaluation.datasetId}, {QStringLiteral("version"), evaluation.datasetVersion}, {QStringLiteral("split"), evaluation.split}}},
        {QStringLiteral("repetitions"), evaluation.repetitions},
        {QStringLiteral("seed"), 1},
        {QStringLiteral("skillCandidates"), id},
        {QStringLiteral("baseline"), QVariantMap{
                                         {QStringLiteral("label"), replaces.isEmpty() ? QStringLiteral("Without the skill") : QStringLiteral("With %1").arg(replaces)},
                                         {QStringLiteral("engine"), engine},
                                         {QStringLiteral("tools"), QVariantMap{{QStringLiteral("permissions"), QVariant(evaluation.permissions)},
                                                                               {QStringLiteral("skills"), QVariantMap{{QStringLiteral("mode"), QStringLiteral("assigned")},
                                                                                                                      {QStringLiteral("assigned"), baselineSkills}}}}},
                                     }},
        {QStringLiteral("candidates"), QVariantList{QVariantMap{
                                           {QStringLiteral("id"), QStringLiteral("candidate")},
                                           {QStringLiteral("label"), QStringLiteral("With %1").arg(candidate.value(QStringLiteral("name")).toString())},
                                           {QStringLiteral("changes"), QVariantMap{{QStringLiteral("tools.skills.assigned"), QVariantList{candidate.value(QStringLiteral("name"))}}}},
                                       }}},
        {QStringLiteral("evaluation"), QVariantMap{{QStringLiteral("primaryMetric"), evaluation.primaryMetric}}},
        {QStringLiteral("limits"), QVariantMap{{QStringLiteral("maxRequests"), 400}, {QStringLiteral("maxConcurrent"), 1}, {QStringLiteral("maxSpendUsd"), 0},
                                               {QStringLiteral("maxRuntimeSeconds"), 7200}, {QStringLiteral("maxTokens"), 5000000}}},
    };
}

namespace
{
bool sameCandidate(const QVariant &item, const QString &name, const QString &hash)
{
    const QVariantMap map = item.toMap();
    return map.value(QStringLiteral("name")).toString() == name && map.value(QStringLiteral("hash")).toString() == hash;
}

bool loaded(const QVariantMap &run, const QString &name, const QString &hash)
{
    for (const QVariant &item : run.value(QStringLiteral("skillCandidates")).toList()) {
        if (sameCandidate(item, name, hash) && item.toMap().value(QStringLiteral("valid"), true).toBool()) {
            return true;
        }
    }
    return false;
}

// A Lab run of `requestId`'s experiment: its run.json, plan.json and
// (when it finished) results.json.
struct RunRecord
{
    QString runId;
    QVariantMap run;
    QVariantMap plan;
    std::optional<QVariantMap> results;
    [[nodiscard]] QString status() const { return run.value(QStringLiteral("status")).toString(); }
    [[nodiscard]] QVariantList candidates() const { return run.value(QStringLiteral("skillCandidates")).toList(); }
};

QList<RunRecord> runsOf(const QString &labRoot, const QString &requestId)
{
    QList<RunRecord> runs;
    const QStringList ids = QDir(QDir(labRoot).filePath(QStringLiteral("runs"))).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &id : ids) {
        const auto plan = Lab::Records::readJson(QDir(Lab::Records::runDirectory(labRoot, id)).filePath(QStringLiteral("plan.json")));
        if (!plan || plan->value(QStringLiteral("definition")).toMap().value(QStringLiteral("skillCandidates")).toString() != requestId) {
            continue;
        }
        const auto run = Lab::Records::readRun(labRoot, id);
        if (!run) {
            continue;
        }
        runs.append({id, *run, *plan, Lab::Records::results(labRoot, id)});
    }
    return runs; // oldest first (run ids sort by time)
}

QVariantMap engineOf(const QVariantMap &plan)
{
    for (const QVariant &item : plan.value(QStringLiteral("variants")).toList()) {
        const QVariantMap engine = item.toMap().value(QStringLiteral("config")).toMap().value(QStringLiteral("engine")).toMap();
        if (!engine.isEmpty()) {
            return {{QStringLiteral("provider"), engine.value(QStringLiteral("provider"))}, {QStringLiteral("model"), engine.value(QStringLiteral("model"))}};
        }
    }
    return {};
}

bool scriptedOnly(const QVariantMap &plan)
{
    bool any = false;
    for (const QVariant &item : plan.value(QStringLiteral("variants")).toList()) {
        any = true;
        if (item.toMap().value(QStringLiteral("config")).toMap().value(QStringLiteral("engine")).toMap().value(QStringLiteral("provider")).toString()
            != QStringLiteral("mock")) {
            return false;
        }
    }
    return any;
}

QVariantMap comparisonOf(const std::optional<QVariantMap> &results)
{
    if (!results) {
        return {};
    }
    for (const QVariant &item : results->value(QStringLiteral("comparisons")).toList()) {
        if (item.toMap().value(QStringLiteral("candidateId")).toString() == QStringLiteral("candidate")) {
            return item.toMap();
        }
    }
    return {};
}

// What the request records about one run: identity first, then outcome.
QVariantMap attempt(const QVariantMap &request, const RunRecord &record)
{
    const QVariantMap candidate = request.value(QStringLiteral("candidate")).toMap();
    const QVariantMap definition = record.plan.value(QStringLiteral("definition")).toMap();
    const QVariantMap dataset = definition.value(QStringLiteral("dataset")).toMap();
    QString candidateHash;
    for (const QVariant &item : record.candidates()) {
        if (item.toMap().value(QStringLiteral("name")).toString() == candidate.value(QStringLiteral("name")).toString()) {
            candidateHash = item.toMap().value(QStringLiteral("hash")).toString();
        }
    }
    QVariantMap out{
        {QStringLiteral("requestId"), request.value(QStringLiteral("id"))},
        {QStringLiteral("runId"), record.runId},
        {QStringLiteral("experimentId"), record.run.value(QStringLiteral("experimentId"), definition.value(QStringLiteral("id")))},
        {QStringLiteral("state"), record.status()},
        {QStringLiteral("candidate"), QVariantMap{{QStringLiteral("name"), candidate.value(QStringLiteral("name"))},
                                                  {QStringLiteral("hash"), candidateHash},
                                                  {QStringLiteral("version"), candidate.value(QStringLiteral("version"))}}},
        {QStringLiteral("baseline"), candidate.value(QStringLiteral("replaces")).toString().isEmpty() ? QStringLiteral("no skill")
                                                                                                    : candidate.value(QStringLiteral("replaces")).toString()},
        {QStringLiteral("dataset"), QVariantMap{{QStringLiteral("id"), dataset.value(QStringLiteral("id"))},
                                                {QStringLiteral("version"), dataset.value(QStringLiteral("version"))},
                                                {QStringLiteral("split"), dataset.value(QStringLiteral("split"))},
                                                {QStringLiteral("sha256"), record.plan.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("sha256"))}}},
        {QStringLiteral("engine"), engineOf(record.plan)},
        {QStringLiteral("scripted"), scriptedOnly(record.plan)},
        {QStringLiteral("createdAt"), record.run.value(QStringLiteral("createdAt"))},
        {QStringLiteral("finishedAt"), record.run.value(QStringLiteral("finishedAt"))},
        {QStringLiteral("progress"), record.run.value(QStringLiteral("progress"))},
    };
    if (record.run.contains(QStringLiteral("statusNote"))) {
        out.insert(QStringLiteral("note"), record.run.value(QStringLiteral("statusNote")));
    }
    const QVariantMap comparison = comparisonOf(record.results);
    if (!comparison.isEmpty()) {
        out.insert(QStringLiteral("verdict"), comparison.value(QStringLiteral("verdict")));
        out.insert(QStringLiteral("summary"), comparison.value(QStringLiteral("summary")));
        out.insert(QStringLiteral("evidence"), comparison.value(QStringLiteral("evidence")));
        out.insert(QStringLiteral("complete"), comparison.value(QStringLiteral("complete")));
        out.insert(QStringLiteral("reasons"), comparison.value(QStringLiteral("reasons")));
        out.insert(QStringLiteral("improved"), comparison.value(QStringLiteral("improved")));
        out.insert(QStringLiteral("regressed"), comparison.value(QStringLiteral("regressed")));
        out.insert(QStringLiteral("coverage"), comparison.value(QStringLiteral("coverage")));
        QVariantList gates;
        for (const QVariant &gate : comparison.value(QStringLiteral("gates")).toList()) {
            const QVariantMap map = gate.toMap();
            gates.append(QVariantMap{{QStringLiteral("metric"), map.value(QStringLiteral("metric"))}, {QStringLiteral("label"), map.value(QStringLiteral("label"))},
                                     {QStringLiteral("mandatory"), map.value(QStringLiteral("mandatory"))}, {QStringLiteral("passed"), map.value(QStringLiteral("passed"))},
                                     {QStringLiteral("reason"), map.value(QStringLiteral("reason"))}});
        }
        out.insert(QStringLiteral("gates"), gates);
        out.insert(QStringLiteral("primaryMetric"), record.results->value(QStringLiteral("primaryMetric")));
    }
    return out;
}

QVariantMap compact(const QVariantMap &attempt)
{
    QVariantMap out;
    for (const QString &key : {QStringLiteral("runId"), QStringLiteral("state"), QStringLiteral("candidate"), QStringLiteral("verdict"),
                               QStringLiteral("evidence"), QStringLiteral("createdAt"), QStringLiteral("superseded")}) {
        if (attempt.contains(key)) {
            out.insert(key, attempt.value(key));
        }
    }
    return out;
}

const QStringList requiredGates{QStringLiteral("reliability.leaks"), QStringLiteral("reliability.budgetViolations")};
}

QString startEvaluation(CoreDatabase &database, const QString &labRoot, const QString &requestId, const Evaluation &evaluation)
{
    reconcile(database, labRoot);
    const QVariantMap request = requireRequest(database, requestId);
    const QString status = request.value(QStringLiteral("status")).toString();
    if (status != QStringLiteral("candidate") && status != QStringLiteral("evaluated")) {
        throw CoreError(QStringLiteral("There's no candidate to evaluate (the request is %1).").arg(status));
    }
    const QString state = request.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("state")).toString();
    if (Lab::Records::isActive(state)) {
        throw CoreError(QStringLiteral("An evaluation of this candidate is already running."));
    }
    QString error;
    const QString runId = Lab::createRun(labRoot, Lab::writeYaml(experimentFor(request, evaluation)), QStringLiteral("toolsmith"), Lab::Authorization{}, &error);
    if (runId.isEmpty()) {
        throw CoreError(QStringLiteral("The Lab didn't accept the evaluation: %1").arg(error));
    }
    reconcile(database, labRoot);
    return runId;
}

QStringList reconcile(CoreDatabase &database, const QString &labRoot)
{
    QStringList changed;
    for (const QVariant &item : ImprovementStore::requests(database)) {
        const QVariantMap request = item.toMap();
        const QString status = request.value(QStringLiteral("status")).toString();
        if (status != QStringLiteral("candidate") && status != QStringLiteral("evaluated")) {
            continue;
        }
        const QVariantMap candidate = request.value(QStringLiteral("candidate")).toMap();
        const QString name = candidate.value(QStringLiteral("name")).toString();
        const QString hash = candidate.value(QStringLiteral("hash")).toString();
        const QList<RunRecord> runs = runsOf(labRoot, request.value(QStringLiteral("id")).toString());
        if (runs.isEmpty()) {
            continue;
        }
        // The current evaluation: the newest run that loaded this candidate,
        // or that hasn't loaded anything yet (queued, or failed before it
        // could) and was made after the candidate.
        const QString candidateSince = request.value(QStringLiteral("updatedAt")).toString();
        const QVariantMap previous = request.value(QStringLiteral("evaluation")).toMap();
        QVariantList history = previous.value(QStringLiteral("history")).toList();
        QStringList known;
        for (const QVariant &entry : std::as_const(history)) {
            known.append(entry.toMap().value(QStringLiteral("runId")).toString());
        }
        int current = -1;
        for (int index = runs.size() - 1; index >= 0; --index) {
            const RunRecord &record = runs.at(index);
            if (loaded(record.run, name, hash)) {
                current = index;
                break;
            }
            if (record.candidates().isEmpty() && !known.contains(record.runId)
                && (previous.value(QStringLiteral("runId")).toString() == record.runId || record.run.value(QStringLiteral("createdAt")).toString() >= candidateSince)) {
                current = index;
                break;
            }
        }
        // Every other run is history: kept, never this candidate's evidence.
        for (int index = 0; index < runs.size(); ++index) {
            if (index == current || known.contains(runs.at(index).runId)) {
                continue;
            }
            QVariantMap old = compact(attempt(request, runs.at(index)));
            old.insert(QStringLiteral("superseded"), true);
            history.prepend(old);
            known.append(runs.at(index).runId);
        }
        QVariantMap evaluation;
        bool evaluated = false;
        if (current >= 0) {
            evaluation = attempt(request, runs.at(current));
            evaluated = runs.at(current).status() == Lab::Records::completed && runs.at(current).results.has_value();
        } else {
            evaluation = {{QStringLiteral("state"), QStringLiteral("none")}};
        }
        if (!history.isEmpty()) {
            evaluation.insert(QStringLiteral("history"), history);
        }
        if (evaluation == previous && evaluated == (status == QStringLiteral("evaluated"))) {
            continue; // nothing new: repeated notifications change nothing
        }
        ImprovementStore::updateEvaluation(database, request.value(QStringLiteral("id")).toString(), evaluation, evaluated);
        changed.append(request.value(QStringLiteral("id")).toString());
    }
    return changed;
}

QVariantMap Eligibility::toMap() const
{
    return {{QStringLiteral("eligible"), eligible}, {QStringLiteral("needsDecision"), needsDecision}, {QStringLiteral("blockers"), blockers},
            {QStringLiteral("decisions"), decisions}, {QStringLiteral("verdict"), verdict}, {QStringLiteral("evidence"), evidence},
            {QStringLiteral("scripted"), scripted}};
}

Eligibility eligibility(CoreDatabase &database, const QString &labRoot, const QString &requestId)
{
    Eligibility result;
    const auto block = [&result](const QString &code, const QString &message) {
        result.blockers.append(QVariantMap{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}});
    };
    const auto decide = [&result](const QString &code, const QString &message) {
        result.decisions.append(QVariantMap{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}});
    };
    const QVariantMap request = requireRequest(database, requestId);
    const QString status = request.value(QStringLiteral("status")).toString();
    const QVariantMap candidate = request.value(QStringLiteral("candidate")).toMap();
    const QVariantMap evaluation = request.value(QStringLiteral("evaluation")).toMap();
    const QString state = evaluation.value(QStringLiteral("state")).toString();
    result.verdict = evaluation.value(QStringLiteral("verdict")).toString();
    result.evidence = evaluation.value(QStringLiteral("evidence")).toString();
    result.scripted = evaluation.value(QStringLiteral("scripted")).toBool();

    if (status == QStringLiteral("withdrawn") || status == QStringLiteral("declined")) {
        block(QStringLiteral("REQUEST_CLOSED"), QStringLiteral("The request was %1.").arg(status));
        return result;
    }
    if (status == QStringLiteral("promoted")) {
        block(QStringLiteral("ALREADY_PROMOTED"), QStringLiteral("This candidate was already promoted."));
        return result;
    }
    if (candidate.isEmpty()) {
        block(QStringLiteral("NO_CANDIDATE"), QStringLiteral("There's no candidate yet."));
        return result;
    }
    if (state.isEmpty() || state == QStringLiteral("none")) {
        block(QStringLiteral("NOT_EVALUATED"), QStringLiteral("This candidate hasn't been evaluated."));
        return result;
    }
    if (Lab::Records::isActive(state)) {
        block(QStringLiteral("RUNNING"), QStringLiteral("The evaluation is still running."));
        return result;
    }
    if (state != Lab::Records::completed || status != QStringLiteral("evaluated")) {
        block(QStringLiteral("RUN_NOT_COMPLETED"), QStringLiteral("The evaluation run ended %1, so it shows nothing; run it again.").arg(state));
        return result;
    }

    // Provenance: the run exists, is this request's experiment, loaded this
    // exact candidate, and compared without and with it.
    const QString runId = evaluation.value(QStringLiteral("runId")).toString();
    const auto run = Lab::Records::readRun(labRoot, runId);
    const auto plan = Lab::Records::readJson(QDir(Lab::Records::runDirectory(labRoot, runId)).filePath(QStringLiteral("plan.json")));
    const auto results = Lab::Records::results(labRoot, runId);
    if (!run || !plan || !results) {
        block(QStringLiteral("INVALID_PROVENANCE"), QStringLiteral("The Lab's records of run %1 are missing.").arg(runId));
        return result;
    }
    if (run->value(QStringLiteral("status")).toString() != Lab::Records::completed) {
        block(QStringLiteral("RUN_NOT_COMPLETED"), QStringLiteral("Run %1 is %2.").arg(runId, run->value(QStringLiteral("status")).toString()));
    }
    if (plan->value(QStringLiteral("definition")).toMap().value(QStringLiteral("skillCandidates")).toString() != requestId
        || results->value(QStringLiteral("runId")).toString() != runId) {
        block(QStringLiteral("WRONG_EXPERIMENT"), QStringLiteral("Run %1 isn't this request's evaluation.").arg(runId));
    }
    const QString name = candidate.value(QStringLiteral("name")).toString();
    const QString hash = candidate.value(QStringLiteral("hash")).toString();
    if (evaluation.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("hash")).toString() != hash || !loaded(*run, name, hash)) {
        block(QStringLiteral("IDENTITY_MISMATCH"), QStringLiteral("The run evaluated another version of %1.").arg(name));
    }
    const SkillPackage::Package files = SkillPackage::load(candidate.value(QStringLiteral("directory")).toString(), SkillPackage::candidate);
    if (!files.valid() || files.hash != hash) {
        block(QStringLiteral("CANDIDATE_CHANGED"), QStringLiteral("The candidate's files changed after it was evaluated; evaluate it again."));
    }
    bool baselineWithout = false;
    bool candidateWith = false;
    for (const QVariant &item : plan->value(QStringLiteral("variants")).toList()) {
        const QVariantMap variant = item.toMap();
        const QVariantMap skills = variant.value(QStringLiteral("config")).toMap().value(QStringLiteral("tools")).toMap().value(QStringLiteral("skills")).toMap();
        const bool assigned = skills.value(QStringLiteral("mode")).toString() != QStringLiteral("off")
                              && skills.value(QStringLiteral("assigned")).toStringList().contains(name);
        if (variant.value(QStringLiteral("id")).toString() == QStringLiteral("candidate")) {
            candidateWith = assigned;
        } else if (variant.value(QStringLiteral("role")).toString() == QStringLiteral("baseline")) {
            baselineWithout = !assigned;
        }
    }
    if (!baselineWithout || !candidateWith) {
        block(QStringLiteral("CANDIDATE_NOT_USED"), QStringLiteral("The run doesn't compare without and with %1.").arg(name));
    }

    // The comparison: complete, every mandatory gate present and passed.
    const QVariantMap comparison = comparisonOf(results);
    if (comparison.isEmpty()) {
        block(QStringLiteral("INVALID_PROVENANCE"), QStringLiteral("The results have no comparison for the candidate."));
        return result;
    }
    result.verdict = comparison.value(QStringLiteral("verdict")).toString();
    result.evidence = comparison.value(QStringLiteral("evidence")).toString();
    const QVariantMap coverage = comparison.value(QStringLiteral("coverage")).toMap();
    if (!comparison.value(QStringLiteral("complete")).toBool() || result.verdict == Lab::verdictIncomplete) {
        block(QStringLiteral("INCOMPLETE"), QStringLiteral("The comparison is incomplete: %1 of %2 candidate trials evaluated (%3 failed, %4 never ran, %5 unevaluated).")
                                                .arg(coverage.value(QStringLiteral("evaluated")).toInt()).arg(coverage.value(QStringLiteral("planned")).toInt())
                                                .arg(coverage.value(QStringLiteral("failed")).toInt()).arg(coverage.value(QStringLiteral("missing")).toInt())
                                                .arg(coverage.value(QStringLiteral("unevaluated")).toInt()));
    }
    QHash<QString, QVariantMap> gates;
    for (const QVariant &gate : comparison.value(QStringLiteral("gates")).toList()) {
        gates.insert(gate.toMap().value(QStringLiteral("metric")).toString(), gate.toMap());
    }
    for (const QString &metric : requiredGates) {
        if (!gates.contains(metric) || !gates.value(metric).value(QStringLiteral("mandatory")).toBool()) {
            block(QStringLiteral("GATE_MISSING"), QStringLiteral("The mandatory %1 gate is missing from the results.").arg(metric));
        }
    }
    for (const QVariantMap &gate : std::as_const(gates)) {
        if (!gate.value(QStringLiteral("mandatory")).toBool()) {
            continue;
        }
        const QVariant passed = gate.value(QStringLiteral("passed"));
        if (!passed.isValid() || passed.isNull()) {
            block(QStringLiteral("GATE_UNEVALUATED"), QStringLiteral("%1 wasn't measured: %2").arg(gate.value(QStringLiteral("label")).toString(), gate.value(QStringLiteral("reason")).toString()));
        } else if (!passed.toBool()) {
            block(QStringLiteral("GATE_FAILED"), QStringLiteral("%1 failed: %2").arg(gate.value(QStringLiteral("label")).toString(), gate.value(QStringLiteral("reason")).toString()));
        }
    }
    if (result.verdict == Lab::verdictRejected) {
        block(QStringLiteral("REJECTED"), QStringLiteral("The Lab rejected the candidate."));
    }

    // What a person may accept, with the verdict kept as it is.
    if (result.blockers.isEmpty()) {
        if (result.verdict != Lab::verdictBetter) {
            decide(QStringLiteral("NOT_BETTER"), QStringLiteral("The Lab's verdict is \"%1\", not an improvement. Promote it only as your own choice.").arg(result.verdict));
        }
        if (scriptedOnly(*plan)) {
            result.scripted = true;
            decide(QStringLiteral("SCRIPTED_EVIDENCE"), QStringLiteral("Scripted models only: this checks that the skill loads and routes, not that it helps a real model."));
        }
    }
    result.eligible = result.blockers.isEmpty();
    result.needsDecision = result.eligible && !result.decisions.isEmpty();
    return result;
}

QVariantMap promote(CoreDatabase &database, const QString &labRoot, const QString &requestId, const QString &exportDirectory, const QVariantMap &decision)
{
    reconcile(database, labRoot);
    const QVariantMap request = requireRequest(database, requestId);
    const Eligibility verdict = eligibility(database, labRoot, requestId);
    if (!verdict.eligible) {
        QStringList reasons;
        for (const QVariant &blocker : verdict.blockers) {
            reasons.append(blocker.toMap().value(QStringLiteral("message")).toString());
        }
        throw CoreError(QStringLiteral("This candidate can't be promoted: %1").arg(reasons.join(QLatin1Char(' '))));
    }
    if (verdict.needsDecision && !decision.value(QStringLiteral("accept")).toBool()) {
        throw CoreError(QStringLiteral("Promoting this candidate needs your explicit decision: the evidence has limits you'd be accepting."));
    }
    const QVariantMap evaluation = request.value(QStringLiteral("evaluation")).toMap();
    const QVariantMap candidate = request.value(QStringLiteral("candidate")).toMap();
    // Promote exactly what was evaluated.
    const QString folder = candidate.value(QStringLiteral("directory")).toString();
    const SkillPackage::Package package = SkillPackage::load(folder, SkillPackage::candidate);
    if (!package.valid() || package.hash != candidate.value(QStringLiteral("hash")).toString()) {
        throw CoreError(QStringLiteral("The candidate changed after it was evaluated; evaluate it again."));
    }
    const QString replaces = candidate.value(QStringLiteral("replaces")).toString();
    const SkillPackage::Package *existing = nullptr;
    const QList<SkillPackage::Package> available = SkillRegistry::discover({});
    if (!replaces.isEmpty()) {
        existing = SkillRegistry::find(available, replaces);
    }
    QVariantMap promotion;
    if (existing && existing->source == SkillPackage::builtIn) {
        // Trusted code changes through review: files for a pull request.
        if (exportDirectory.isEmpty()) {
            throw CoreError(QStringLiteral("%1 is built in: choose a folder to export the improved skill to, for a pull request.").arg(replaces));
        }
        QString error;
        const QString written = SkillRegistry::exportTo(package, exportDirectory, &error);
        if (written.isEmpty()) {
            throw CoreError(error);
        }
        promotion = {{QStringLiteral("as"), QStringLiteral("export")}, {QStringLiteral("path"), written},
                     {QStringLiteral("note"), QStringLiteral("Built-in skills change through a pull request: replace frontend/src/Core/Domains/Skills/builtin/%1 with this.").arg(replaces)}};
    } else {
        // The person's own skill: new, or replacing their own (not an import).
        const QString name = existing ? replaces : package.name;
        QString error;
        const SkillPackage::Package saved = SkillRegistry::saveUserSkill(name, package.description, package.body, &error);
        if (!error.isEmpty() || !saved.valid()) {
            throw CoreError(error.isEmpty() ? QStringLiteral("Couldn't save the skill.") : error);
        }
        promotion = {{QStringLiteral("as"), QStringLiteral("user-skill")}, {QStringLiteral("name"), saved.name}, {QStringLiteral("hash"), saved.hash}};
    }
    // The decision as made: the Lab's verdict unchanged, the evidence, the
    // limits a person accepted.
    QVariantList accepted;
    for (const QVariant &item : verdict.decisions) {
        accepted.append(item.toMap().value(QStringLiteral("code")));
    }
    promotion.insert(QStringLiteral("runId"), evaluation.value(QStringLiteral("runId")));
    promotion.insert(QStringLiteral("candidateHash"), package.hash);
    promotion.insert(QStringLiteral("verdict"), verdict.verdict);
    promotion.insert(QStringLiteral("evidence"), verdict.evidence);
    promotion.insert(QStringLiteral("scripted"), verdict.scripted);
    promotion.insert(QStringLiteral("acceptedLimits"), accepted);
    if (!accepted.isEmpty()) {
        promotion.insert(QStringLiteral("note"), decision.value(QStringLiteral("note")).toString().left(2000));
    }
    promotion.insert(QStringLiteral("decidedBy"), QStringLiteral("person"));
    return ImprovementStore::markPromoted(database, requestId, promotion);
}
}
