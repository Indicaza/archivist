#include "toolsmith.h"

#include "improvement_store.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/Skills/skill_package.h"
#include "Core/Domains/Skills/skill_registry.h"
#include "Core/core_error.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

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

QVariantMap recordEvaluation(CoreDatabase &database, const QString &requestId, const QVariantMap &results, const QVariantMap &run)
{
    const QVariantMap request = requireRequest(database, requestId);
    const QVariantMap candidate = request.value(QStringLiteral("candidate")).toMap();
    // The run must have evaluated this request's current candidate.
    bool ranThisCandidate = false;
    for (const QVariant &item : run.value(QStringLiteral("skillCandidates")).toList()) {
        if (item.toMap().value(QStringLiteral("name")) == candidate.value(QStringLiteral("name")) && item.toMap().value(QStringLiteral("hash")) == candidate.value(QStringLiteral("hash"))) {
            ranThisCandidate = true;
        }
    }
    if (!ranThisCandidate) {
        throw CoreError(QStringLiteral("That Lab run didn't evaluate this request's current candidate."));
    }
    QVariantMap comparison;
    for (const QVariant &item : results.value(QStringLiteral("comparisons")).toList()) {
        if (item.toMap().value(QStringLiteral("candidateId")).toString() == QStringLiteral("candidate")) {
            comparison = item.toMap();
        }
    }
    if (comparison.isEmpty()) {
        throw CoreError(QStringLiteral("The results have no comparison for the candidate."));
    }
    bool gatesPassed = true;
    QStringList broken;
    for (const QVariant &gate : comparison.value(QStringLiteral("gates")).toList()) {
        if (gate.toMap().value(QStringLiteral("mandatory")).toBool() && !gate.toMap().value(QStringLiteral("passed")).toBool()) {
            gatesPassed = false;
            broken.append(gate.toMap().value(QStringLiteral("label")).toString());
        }
    }
    return ImprovementStore::recordEvaluation(database, requestId,
                                             {{QStringLiteral("labRunId"), results.value(QStringLiteral("runId"))},
                                              {QStringLiteral("experimentId"), results.value(QStringLiteral("experimentId"))},
                                              {QStringLiteral("candidateHash"), candidate.value(QStringLiteral("hash"))},
                                              {QStringLiteral("verdict"), comparison.value(QStringLiteral("verdict"))},
                                              {QStringLiteral("summary"), comparison.value(QStringLiteral("summary"))},
                                              {QStringLiteral("evidence"), comparison.value(QStringLiteral("evidence"))},
                                              {QStringLiteral("complete"), comparison.value(QStringLiteral("complete"))},
                                              {QStringLiteral("primaryMetric"), results.value(QStringLiteral("primaryMetric"))},
                                              {QStringLiteral("mandatoryGatesPassed"), gatesPassed},
                                              {QStringLiteral("brokenGates"), broken}});
}

QVariantMap promote(CoreDatabase &database, const QString &requestId, const QString &exportDirectory)
{
    const QVariantMap request = requireRequest(database, requestId);
    const QVariantMap evaluation = request.value(QStringLiteral("evaluation")).toMap();
    if (request.value(QStringLiteral("status")).toString() != QStringLiteral("evaluated") || evaluation.isEmpty()) {
        throw CoreError(QStringLiteral("Evaluate the candidate before promoting it."));
    }
    if (!evaluation.value(QStringLiteral("mandatoryGatesPassed")).toBool()) {
        throw CoreError(QStringLiteral("The evaluation broke a gate (%1); the candidate can't be promoted.")
                            .arg(evaluation.value(QStringLiteral("brokenGates")).toStringList().join(QStringLiteral(", "))));
    }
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
    return ImprovementStore::markPromoted(database, requestId, promotion);
}
}
