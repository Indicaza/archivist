#include "quartermaster.h"

#include "improvement_store.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Support/json_values.h"

#include <QCryptographicHash>
#include <QHash>
#include <QMap>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace Quartermaster
{
namespace
{
struct Call
{
    QString runKey; // a chat run id, or task:<id>:<attempt>
    QString tool;
    QString status;
    QString errorCode;
    QString errorMessage;
    QString input;
    qint64 outputChars = -1; // -1: not recorded
    double durationMs = -1;
    QString model; // empty for tasks
    QString at;
};

QString fingerprintOf(const QString &kind, const QString &subject)
{
    return QString::fromLatin1(QCryptographicHash::hash((kind + QLatin1Char('|') + subject).toUtf8(), QCryptographicHash::Sha1).toHex());
}

double percentile(QList<double> values, double p)
{
    if (values.isEmpty()) {
        return -1;
    }
    std::sort(values.begin(), values.end());
    return values.at(std::clamp(static_cast<qsizetype>(std::ceil(p * values.size())) - 1, qsizetype(0), values.size() - 1));
}

QVariantMap sample(const Call &call)
{
    QVariantMap out{{QStringLiteral("run"), call.runKey}, {QStringLiteral("at"), call.at}, {QStringLiteral("status"), call.status}};
    if (!call.errorCode.isEmpty()) {
        out.insert(QStringLiteral("error"), call.errorCode);
    }
    if (!call.errorMessage.isEmpty()) {
        out.insert(QStringLiteral("message"), call.errorMessage.left(200));
    }
    return out;
}

QString percent(double share)
{
    return QStringLiteral("%1%").arg(qRound(share * 100));
}

bool succeeded(const Call &call)
{
    return call.status == QStringLiteral("completed");
}

bool failed(const Call &call)
{
    return call.status == QStringLiteral("failed") || call.status == QStringLiteral("refused");
}

QSet<QString> descriptionWords(const QString &text)
{
    static const QRegularExpression word(QStringLiteral("[a-z]{4,}"));
    static const QSet<QString> stop{QStringLiteral("file"), QStringLiteral("files"), QStringLiteral("this"), QStringLiteral("that"), QStringLiteral("with"),
                                    QStringLiteral("from"), QStringLiteral("when"), QStringLiteral("each"), QStringLiteral("only"), QStringLiteral("returns")};
    QSet<QString> out;
    for (auto it = word.globalMatch(text.toLower()); it.hasNext();) {
        const QString w = it.next().captured(0);
        if (!stop.contains(w)) {
            out.insert(w);
        }
    }
    return out;
}
}

QVariantMap analyze(CoreDatabase &database, const Options &options)
{
    const QDateTime now = options.now.isValid() ? options.now : QDateTime::currentDateTimeUtc();
    const QString since = now.addDays(-options.days).toUTC().toString(Qt::ISODateWithMs);

    // ---- the records ------------------------------------------------------
    QList<Call> calls;
    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral(
                                          "SELECT e.run_id, e.tool_id, e.status, e.error_code, e.error_message, e.input_json, length(e.output_json) AS output_chars, "
                                          "e.duration_ms, r.model, e.requested_at FROM ai_tool_executions e LEFT JOIN ai_runs r ON r.id = e.run_id "
                                          "WHERE e.requested_at >= ? ORDER BY e.run_id, e.requested_at, e.rowid"))
                                      .bind(1, since)
                                      .all()) {
        calls.append({row.value(QStringLiteral("run_id")).toString(), row.value(QStringLiteral("tool_id")).toString(), row.value(QStringLiteral("status")).toString(),
                      row.value(QStringLiteral("error_code")).toString(), row.value(QStringLiteral("error_message")).toString(),
                      row.value(QStringLiteral("input_json")).toString(),
                      row.value(QStringLiteral("output_chars")).isNull() ? -1 : row.value(QStringLiteral("output_chars")).toLongLong(),
                      row.value(QStringLiteral("duration_ms")).isNull() ? -1 : row.value(QStringLiteral("duration_ms")).toDouble(),
                      row.value(QStringLiteral("model")).toString(), row.value(QStringLiteral("requested_at")).toString()});
    }
    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral(
                                          "SELECT task_id, attempt, tool_id, status, error_code, error_message, input_json, length(output_summary_json) AS output_chars, "
                                          "duration_ms, started_at FROM agent_task_tool_calls WHERE started_at >= ? ORDER BY task_id, attempt, round, started_at, rowid"))
                                      .bind(1, since)
                                      .all()) {
        calls.append({QStringLiteral("task:%1:%2").arg(row.value(QStringLiteral("task_id")).toString()).arg(row.value(QStringLiteral("attempt")).toInt()),
                      row.value(QStringLiteral("tool_id")).toString(), row.value(QStringLiteral("status")).toString(),
                      row.value(QStringLiteral("error_code")).toString(), row.value(QStringLiteral("error_message")).toString(),
                      row.value(QStringLiteral("input_json")).toString(), -1,
                      row.value(QStringLiteral("duration_ms")).isNull() ? -1 : row.value(QStringLiteral("duration_ms")).toDouble(), QString(),
                      row.value(QStringLiteral("started_at")).toString()});
    }
    const int chatRuns = database.prepare(QStringLiteral("SELECT COUNT(*) FROM ai_runs WHERE started_at >= ?")).bind(1, since).scalar().toInt();
    const int taskRuns = database.prepare(QStringLiteral("SELECT COUNT(DISTINCT task_id || ':' || attempt) FROM agent_task_tool_calls WHERE started_at >= ?"))
                             .bind(1, since)
                             .scalar()
                             .toInt();

    QHash<QString, QList<Call>> byTool;
    QMap<QString, QList<Call>> byRun; // ordered: the same input gives the same report
    for (const Call &call : std::as_const(calls)) {
        byTool[call.tool].append(call);
        byRun[call.runKey].append(call);
    }
    QHash<QString, const AITools::Definition *> definitions;
    for (const AITools::Definition &definition : AITools::definitions()) {
        definitions.insert(definition.id, &definition);
    }
    QStringList toolIds = byTool.keys();
    std::sort(toolIds.begin(), toolIds.end());

    QVariantList findings;
    QVariantList insufficient;
    const auto add = [&](const QString &kind, const QString &subject, const QString &severity, const QString &title, const QString &detail,
                         const QVariantMap &evidence) {
        findings.append(QVariantMap{{QStringLiteral("kind"), kind}, {QStringLiteral("subject"), subject}, {QStringLiteral("severity"), severity},
                                    {QStringLiteral("title"), title}, {QStringLiteral("detail"), detail}, {QStringLiteral("evidence"), evidence},
                                    {QStringLiteral("fingerprint"), fingerprintOf(kind, subject)}});
    };
    const auto samplesOf = [](const QList<Call> &list, auto keep) {
        QVariantList out;
        for (auto it = list.crbegin(); it != list.crend() && out.size() < 5; ++it) {
            if (keep(*it)) {
                out.append(sample(*it));
            }
        }
        return out;
    };

    // ---- per tool -----------------------------------------------------------
    int judgedTools = 0;
    for (const QString &tool : std::as_const(toolIds)) {
        const QList<Call> &list = byTool.value(tool);
        if (list.size() < options.minimumCalls) {
            continue;
        }
        ++judgedTools;
        int failures = 0;
        int invalid = 0;
        QMap<QString, int> codes;
        QList<double> durations;
        QList<double> sizes;
        for (const Call &call : list) {
            if (failed(call)) {
                ++failures;
                codes[call.errorCode.isEmpty() ? QStringLiteral("unknown") : call.errorCode] += 1;
            }
            if (call.errorCode == QStringLiteral("invalid_input")) {
                ++invalid;
            }
            if (call.durationMs >= 0 && succeeded(call)) {
                durations.append(call.durationMs);
            }
            if (call.outputChars >= 0 && succeeded(call)) {
                sizes.append(static_cast<double>(call.outputChars));
            }
        }
        QVariantMap codeCounts;
        for (auto it = codes.constBegin(); it != codes.constEnd(); ++it) {
            codeCounts.insert(it.key(), it.value());
        }
        const double rate = double(failures) / list.size();
        if (rate >= 0.3) {
            add(QStringLiteral("failing-tool"), tool, rate >= 0.5 ? QStringLiteral("problem") : QStringLiteral("warning"),
                QStringLiteral("%1 fails %2 of the time").arg(tool, percent(rate)),
                QStringLiteral("%1 of %2 calls in %3 days failed.").arg(failures).arg(list.size()).arg(options.days),
                {{QStringLiteral("calls"), list.size()}, {QStringLiteral("failures"), failures}, {QStringLiteral("errors"), codeCounts},
                 {QStringLiteral("samples"), samplesOf(list, failed)}});
        }
        if (invalid >= 3) {
            add(QStringLiteral("invalid-arguments"), tool, invalid * 4 >= list.size() ? QStringLiteral("warning") : QStringLiteral("info"),
                QStringLiteral("Models often call %1 with invalid arguments").arg(tool),
                QStringLiteral("%1 of %2 calls were refused as invalid. Its description or example may be unclear to the models that use it.").arg(invalid).arg(list.size()),
                {{QStringLiteral("calls"), list.size()}, {QStringLiteral("invalid"), invalid},
                 {QStringLiteral("samples"), samplesOf(list, [](const Call &call) { return call.errorCode == QStringLiteral("invalid_input"); })}});
        }
        const AITools::Definition *definition = definitions.value(tool);
        const QString latency = definition ? definition->traits.latency : QString();
        const double budget = latency == QStringLiteral("instant") ? 50 : latency == QStringLiteral("fast") ? 1000 : -1;
        const double p95 = percentile(durations, 0.95);
        if (budget > 0 && durations.size() >= options.minimumCalls && p95 > budget) {
            add(QStringLiteral("slow-tool"), tool, p95 > budget * 4 ? QStringLiteral("problem") : QStringLiteral("warning"),
                QStringLiteral("%1 is slower than it promises").arg(tool),
                QStringLiteral("p95 %1 ms over %2 calls; it is described as %3 (under %4 ms).").arg(qRound(p95)).arg(durations.size()).arg(latency).arg(qRound(budget)),
                {{QStringLiteral("p50Ms"), qRound(percentile(durations, 0.5))}, {QStringLiteral("p95Ms"), qRound(p95)}, {QStringLiteral("samples"), durations.size()},
                 {QStringLiteral("latency"), latency}});
        }
        const double sizeP95 = percentile(sizes, 0.95);
        if (sizes.size() >= options.minimumCalls && sizeP95 > 16000) {
            add(QStringLiteral("large-results"), tool, QStringLiteral("info"), QStringLiteral("%1 returns large results").arg(tool),
                QStringLiteral("p95 result %1 characters over %2 calls; a model's result budget is usually 16,000 or less.").arg(qRound(sizeP95)).arg(sizes.size()),
                {{QStringLiteral("p95Chars"), qRound(sizeP95)}, {QStringLiteral("samples"), sizes.size()}});
        }
        // Models: the same tool working for one model and not another.
        QHash<QString, QPair<int, int>> perModel; // model -> (calls, failures)
        for (const Call &call : list) {
            if (!call.model.isEmpty()) {
                perModel[call.model].first += 1;
                perModel[call.model].second += failed(call) ? 1 : 0;
            }
        }
        QStringList models;
        for (auto it = perModel.constBegin(); it != perModel.constEnd(); ++it) {
            if (it.value().first >= options.minimumCalls) {
                models.append(it.key());
            }
        }
        std::sort(models.begin(), models.end());
        if (models.size() >= 2) {
            const auto rateOf = [&](const QString &model) { return double(perModel.value(model).second) / perModel.value(model).first; };
            std::sort(models.begin(), models.end(), [&](const QString &a, const QString &b) { return rateOf(a) < rateOf(b) || (rateOf(a) == rateOf(b) && a < b); });
            const QString best = models.first();
            const QString worst = models.last();
            if (rateOf(worst) - rateOf(best) >= 0.25) {
                QVariantMap byModel;
                for (const QString &model : models) {
                    byModel.insert(model, QVariantMap{{QStringLiteral("calls"), perModel.value(model).first}, {QStringLiteral("failures"), perModel.value(model).second}});
                }
                add(QStringLiteral("model-difference"), tool + QLatin1Char('@') + worst, QStringLiteral("warning"),
                    QStringLiteral("%1 fails more with %2").arg(tool, worst),
                    QStringLiteral("%1 of %2's calls failed, against %3 with %4. A model profile or a shorter description may help it.")
                        .arg(percent(rateOf(worst)), worst, percent(rateOf(best)), best),
                    {{QStringLiteral("models"), byModel}});
            }
        }
    }
    if (judgedTools == 0) {
        insufficient.append(QVariantMap{{QStringLiteral("rule"), QStringLiteral("per-tool health")},
                                        {QStringLiteral("reason"), QStringLiteral("No tool was called %1 times or more in %2 days.").arg(options.minimumCalls).arg(options.days)}});
    }

    // ---- within a reply -----------------------------------------------------
    QHash<QString, QVariantList> repeats;      // tool -> samples
    QHash<QString, int> repeatCounts;
    QHash<QString, int> switches;              // "a>b" -> count
    QHash<QString, QVariantList> switchSamples;
    QHash<QString, QSet<QString>> sequences;   // "a b c" -> runs
    int emptyFinds = 0;
    QVariantList emptyFindSamples;
    for (auto run = byRun.constBegin(); run != byRun.constEnd(); ++run) {
        const QList<Call> &list = run.value();
        QSet<QString> seen;
        for (qsizetype i = 0; i < list.size(); ++i) {
            const Call &call = list.at(i);
            const QString key = call.tool + QLatin1Char('\n') + call.input;
            if (succeeded(call) && seen.contains(key) && definitions.value(call.tool) && definitions.value(call.tool)->traits.idempotent) {
                repeatCounts[call.tool] += 1;
                if (repeats[call.tool].size() < 5) {
                    repeats[call.tool].append(sample(call));
                }
            }
            if (succeeded(call)) {
                seen.insert(key);
            }
            if (i + 1 < list.size() && failed(call) && list.at(i + 1).tool != call.tool && succeeded(list.at(i + 1))) {
                const QString pair = call.tool + QLatin1Char('>') + list.at(i + 1).tool;
                switches[pair] += 1;
                if (switchSamples[pair].size() < 5) {
                    switchSamples[pair].append(sample(call));
                }
            }
            if (i + 2 < list.size()) {
                sequences[QStringLiteral("%1 → %2 → %3").arg(call.tool, list.at(i + 1).tool, list.at(i + 2).tool)].insert(run.key());
            }
            if (call.tool == QStringLiteral("tools_find") && succeeded(call)) {
                // What it found isn't stored for tasks; for chats the output says.
            }
        }
    }
    // tools_find that activated nothing: an agent looked for something missing.
    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral("SELECT run_id, input_json, requested_at FROM ai_tool_executions WHERE tool_id = 'tools_find' AND status = 'completed' "
                                                              "AND requested_at >= ? AND json_array_length(json_extract(output_json, '$.activated')) = 0 ORDER BY requested_at DESC"))
                                      .bind(1, since)
                                      .all()) {
        ++emptyFinds;
        if (emptyFindSamples.size() < 5) {
            emptyFindSamples.append(QVariantMap{{QStringLiteral("run"), row.value(QStringLiteral("run_id"))},
                                                {QStringLiteral("query"), JsonValues::parseObject(row.value(QStringLiteral("input_json")).toString()).value(QStringLiteral("query"))},
                                                {QStringLiteral("at"), row.value(QStringLiteral("requested_at"))}});
        }
    }
    QStringList repeated = repeatCounts.keys();
    std::sort(repeated.begin(), repeated.end());
    for (const QString &tool : std::as_const(repeated)) {
        if (repeatCounts.value(tool) >= 3) {
            add(QStringLiteral("repeated-calls"), tool, QStringLiteral("warning"), QStringLiteral("%1 is called again with the same arguments").arg(tool),
                QStringLiteral("%1 times in %2 days a reply repeated a call it had already made, with the same input and nothing changed in between.")
                    .arg(repeatCounts.value(tool))
                    .arg(options.days),
                {{QStringLiteral("repeats"), repeatCounts.value(tool)}, {QStringLiteral("samples"), repeats.value(tool)}});
        }
    }
    QStringList pairs = switches.keys();
    std::sort(pairs.begin(), pairs.end());
    for (const QString &pair : std::as_const(pairs)) {
        if (switches.value(pair) >= 3) {
            const QStringList parts = pair.split(QLatin1Char('>'));
            add(QStringLiteral("confused-tools"), pair, QStringLiteral("warning"), QStringLiteral("Models try %1 when %2 is what works").arg(parts.first(), parts.last()),
                QStringLiteral("%1 times a failed %2 call was followed by a successful %3. Their descriptions may need to say when to use which.")
                    .arg(switches.value(pair))
                    .arg(parts.first(), parts.last()),
                {{QStringLiteral("times"), switches.value(pair)}, {QStringLiteral("samples"), switchSamples.value(pair)}});
        }
    }
    QStringList chains = sequences.keys();
    std::sort(chains.begin(), chains.end());
    for (const QString &chain : std::as_const(chains)) {
        const QStringList parts = chain.split(QStringLiteral(" → "));
        if (sequences.value(chain).size() >= 5 && QSet<QString>(parts.begin(), parts.end()).size() > 1) {
            QStringList runs = sequences.value(chain).values();
            std::sort(runs.begin(), runs.end());
            add(QStringLiteral("repeated-sequence"), chain, QStringLiteral("info"), QStringLiteral("A frequent sequence: %1").arg(chain),
                QStringLiteral("%1 replies made these three calls in a row. A skill or one combined tool might save rounds.").arg(runs.size()),
                {{QStringLiteral("runs"), runs.size()}, {QStringLiteral("samples"), QVariant(runs.mid(0, 5))}});
        }
    }
    if (emptyFinds >= 2) {
        add(QStringLiteral("missing-capability"), QStringLiteral("tools_find"), QStringLiteral("info"), QStringLiteral("Agents looked for tools that don't exist"),
            QStringLiteral("%1 searches with tools_find found nothing to offer.").arg(emptyFinds),
            {{QStringLiteral("searches"), emptyFinds}, {QStringLiteral("samples"), emptyFindSamples}});
    }

    // ---- skills -------------------------------------------------------------
    QHash<QString, int> listed;
    QHash<QString, int> loaded;
    QHash<QString, int> loadedFailed;
    int skillOffers = 0;
    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral("SELECT e.run_id, e.payload_json, r.status FROM ai_run_events e JOIN ai_runs r ON r.id = e.run_id "
                                                              "WHERE e.event_type = 'skills.resolved' AND e.created_at >= ?"))
                                      .bind(1, since)
                                      .all()) {
        ++skillOffers;
        const QString runId = row.value(QStringLiteral("run_id")).toString();
        QSet<QString> loadedHere;
        for (const Call &call : byRun.value(runId)) {
            if (call.tool == QStringLiteral("skills_load") && succeeded(call)) {
                loadedHere.insert(JsonValues::parseObject(call.input).value(QStringLiteral("name")).toString());
            }
        }
        for (const QVariant &item : JsonValues::parseObject(row.value(QStringLiteral("payload_json")).toString()).value(QStringLiteral("skills")).toList()) {
            const QVariantMap choice = item.toMap();
            const QString name = choice.value(QStringLiteral("name")).toString();
            const QString state = choice.value(QStringLiteral("state")).toString();
            if (state == QStringLiteral("listed") || state == QStringLiteral("loaded")) {
                listed[name] += 1;
                if (state == QStringLiteral("loaded") || loadedHere.contains(name)) {
                    loaded[name] += 1;
                    if (row.value(QStringLiteral("status")).toString() != QStringLiteral("completed")) {
                        loadedFailed[name] += 1;
                    }
                }
            }
        }
    }
    QStringList skills = listed.keys();
    std::sort(skills.begin(), skills.end());
    for (const QString &skill : std::as_const(skills)) {
        const int offers = listed.value(skill);
        if (offers < options.minimumCalls) {
            continue;
        }
        const double use = double(loaded.value(skill)) / offers;
        if (use < 0.2) {
            add(QStringLiteral("skill-activation"), skill, QStringLiteral("info"), QStringLiteral("%1 is listed but rarely used").arg(skill),
                QStringLiteral("Listed in %1 replies, loaded in %2. Its description may match messages it doesn't help with.").arg(offers).arg(loaded.value(skill)),
                {{QStringLiteral("listed"), offers}, {QStringLiteral("loaded"), loaded.value(skill)}});
        }
        if (loaded.value(skill) >= options.minimumCalls && double(loadedFailed.value(skill)) / loaded.value(skill) >= 0.3) {
            add(QStringLiteral("skill-outcome"), skill, QStringLiteral("warning"), QStringLiteral("Replies that use %1 often fail").arg(skill),
                QStringLiteral("%1 of %2 replies that loaded it didn't complete.").arg(loadedFailed.value(skill)).arg(loaded.value(skill)),
                {{QStringLiteral("loaded"), loaded.value(skill)}, {QStringLiteral("failed"), loadedFailed.value(skill)}});
        }
    }
    if (skillOffers < options.minimumCalls) {
        insufficient.append(QVariantMap{{QStringLiteral("rule"), QStringLiteral("skill activation")},
                                        {QStringLiteral("reason"), QStringLiteral("Skills were offered in %1 replies; %2 are needed to judge one.").arg(skillOffers).arg(options.minimumCalls)}});
    }

    // ---- the catalog --------------------------------------------------------
    if (chatRuns + taskRuns >= options.minimumRuns) {
        for (const AITools::Definition &definition : AITools::definitions()) {
            if (!byTool.contains(definition.id)) {
                add(QStringLiteral("unused-tool"), definition.id, QStringLiteral("info"), QStringLiteral("%1 wasn't used").arg(definition.id),
                    QStringLiteral("No call in %1 replies over %2 days. Rarely needed isn't the same as useless: nothing is removed.").arg(chatRuns + taskRuns).arg(options.days),
                    {{QStringLiteral("replies"), chatRuns + taskRuns}, {QStringLiteral("family"), definition.traits.family}});
            }
        }
    } else {
        insufficient.append(QVariantMap{{QStringLiteral("rule"), QStringLiteral("unused tools")},
                                        {QStringLiteral("reason"), QStringLiteral("%1 replies in %2 days; %3 are needed before an unused tool means anything.")
                                                                         .arg(chatRuns + taskRuns)
                                                                         .arg(options.days)
                                                                         .arg(options.minimumRuns)}});
    }
    // Overlap: two tools whose descriptions share most of their words.
    const QList<AITools::Definition> &all = AITools::definitions();
    for (qsizetype i = 0; i < all.size(); ++i) {
        const QSet<QString> a = descriptionWords(all.at(i).description);
        for (qsizetype j = i + 1; j < all.size(); ++j) {
            if (all.at(i).traits.family != all.at(j).traits.family) {
                continue;
            }
            const QSet<QString> b = descriptionWords(all.at(j).description);
            const QSet<QString> shared = QSet<QString>(a).intersect(b);
            const qsizetype together = QSet<QString>(a).unite(b).size();
            if (together >= 6 && double(shared.size()) / together >= 0.6) {
                add(QStringLiteral("overlapping-tools"), all.at(i).id + QLatin1Char('+') + all.at(j).id, QStringLiteral("info"),
                    QStringLiteral("%1 and %2 are described almost alike").arg(all.at(i).id, all.at(j).id),
                    QStringLiteral("Their descriptions share %1 of %2 words; a small model may not tell them apart.").arg(shared.size()).arg(together), {});
            }
        }
    }

    return {
        {QStringLiteral("window"), QVariantMap{{QStringLiteral("days"), options.days}, {QStringLiteral("since"), since}}},
        {QStringLiteral("coverage"), QVariantMap{{QStringLiteral("chatRuns"), chatRuns}, {QStringLiteral("taskRuns"), taskRuns},
                                                 {QStringLiteral("calls"), calls.size()}, {QStringLiteral("skillOffers"), skillOffers}}},
        {QStringLiteral("findings"), findings},
        {QStringLiteral("insufficient"), insufficient},
    };
}

QVariantMap review(CoreDatabase &database, const Options &options)
{
    QVariantMap report = analyze(database, options);
    QVariantList stored;
    for (const QVariant &item : report.value(QStringLiteral("findings")).toList()) {
        const QVariantMap finding = item.toMap();
        stored.append(ImprovementStore::upsertFinding(database, {finding.value(QStringLiteral("kind")).toString(), finding.value(QStringLiteral("subject")).toString(),
                                                                finding.value(QStringLiteral("severity")).toString(), finding.value(QStringLiteral("title")).toString(),
                                                                finding.value(QStringLiteral("detail")).toString(), finding.value(QStringLiteral("evidence")).toMap(),
                                                                finding.value(QStringLiteral("fingerprint")).toString()}));
    }
    report.insert(QStringLiteral("findings"), stored);
    return report;
}
}
