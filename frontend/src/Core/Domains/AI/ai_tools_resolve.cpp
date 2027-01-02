// Capability resolution, presentation and discovery (ai_tools.h): which
// tools a run is offered, which it can find, which it can't use and why;
// how a definition is described to a model; and tools_find, the one tool
// that searches the rest. Deterministic, no model call, no database.
#include "ai_tools.h"
#include "ai_tools_definition.h"
#include "ai_tools_input.h"

#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Support/json_values.h"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace AITools
{
namespace
{
// Families that work on the run's Library (no Library: unavailable).
// Families whose core tools come with every run that can use them: reading
// and searching the Library. Every other family is offered when the message
// points at it, or activated through tools_find.
bool alwaysOn(const QString &family)
{
    return family == QStringLiteral("read") || family == QStringLiteral("search");
}

bool needsLibrary(const QString &family)
{
    static const QSet<QString> families{
        QStringLiteral("read"), QStringLiteral("search"), QStringLiteral("edit"), QStringLiteral("git"),
        QStringLiteral("execute"), QStringLiteral("verify"),
    };
    return families.contains(family);
}

// When a run is over its budget, families are deferred in this order
// (first deferred first); core tools and tools the run activated never are.
// Git reads go before commands: a message that asks to run something needs
// run_command more than history.
int deferralRank(const QString &family)
{
    static const QStringList order{
        QStringLiteral("lab"), QStringLiteral("toolsmith"), QStringLiteral("help"), QStringLiteral("agents"), QStringLiteral("tasks"),
        QStringLiteral("integration"), QStringLiteral("requests"), QStringLiteral("skills"), QStringLiteral("artifacts"),
        QStringLiteral("verify"), QStringLiteral("git"), QStringLiteral("execute"), QStringLiteral("workspace"),
        QStringLiteral("edit"), QStringLiteral("studio"),
    };
    const qsizetype index = order.indexOf(family);
    return index < 0 ? static_cast<int>(order.size()) : static_cast<int>(index);
}

qint64 presentedBytes(const Definition &tool)
{
    return tool.id.size() + tool.description.toUtf8().size() + JsonValues::toJson(tool.schema).size() + 40;
}

QString describe(const Definition &tool, bool guidance, bool examples)
{
    QString text = tool.description;
    if (guidance && !tool.traits.useWhen.isEmpty()) {
        text += QStringLiteral(" Use when: ") + tool.traits.useWhen;
        if (!tool.traits.avoidWhen.isEmpty()) {
            text += QStringLiteral(" Not for: ") + tool.traits.avoidWhen;
        }
    }
    if (examples && !tool.traits.example.isEmpty()) {
        text += QStringLiteral(" Example: ") + tool.traits.example;
    }
    return text;
}

QStringList words(const QString &text)
{
    static const QRegularExpression separators(QStringLiteral("[^\\p{L}\\p{N}]+"));
    QStringList result;
    for (const QString &word : text.toLower().split(separators, Qt::SkipEmptyParts)) {
        if (word.size() > 2) {
            result.append(word);
        }
    }
    return result;
}

// tools_find: the run's own discovery hook does the work (it owns the
// resolution and activates matches for the next round).
QVariantMap findTools(const QVariantMap &input, Context &context)
{
    if (!context.discover) {
        throw ToolError(QStringLiteral("execution_failed"), QStringLiteral("Tool discovery isn't available in this run."));
    }
    return context.discover(input);
}
}

QStringList Resolution::ids(const QString &state) const
{
    QStringList result;
    for (const Offer &offer : offers) {
        if (offer.state == state) {
            result.append(offer.toolId);
        }
    }
    return result;
}

QStringList Resolution::missingPermissions() const
{
    QSet<QString> missing;
    for (const Offer &offer : offers) {
        if (offer.state == QStringLiteral("withheld") && offer.reason == QStringLiteral("permission")) {
            missing.insert(offer.detail);
        }
    }
    QStringList ordered;
    for (const QString &id : AgentPolicy::permissionIds()) {
        if (missing.contains(id)) {
            ordered.append(id);
        }
    }
    return ordered;
}

QVariantMap Resolution::toMap() const
{
    QVariantList offered;
    QVariantList deferred;
    QVariantList withheld;
    for (const Offer &offer : offers) {
        const QVariantMap entry{
            {QStringLiteral("tool"), offer.toolId},
            {QStringLiteral("family"), offer.family},
            {QStringLiteral("reason"), offer.reason},
            {QStringLiteral("detail"), offer.detail},
        };
        (offer.state == QStringLiteral("offered") ? offered : offer.state == QStringLiteral("deferred") ? deferred : withheld).append(entry);
    }
    return {
        {QStringLiteral("offered"), offered},
        {QStringLiteral("deferred"), deferred},
        {QStringLiteral("withheld"), withheld},
    };
}

Resolution resolve(const ResolveRequest &request)
{
    Resolution resolution;
    QList<const Definition *> candidates;

    for (const Definition &tool : definitions()) {
        Offer offer;
        offer.toolId = tool.id;
        offer.family = tool.traits.family;
        if (tool.executionMode == discoverMode) {
            continue; // tools_find is added last, only when there is something to find
        }
        const auto needed = requiredAgentPermission(tool.id);
        // A task's own worktree is a delegated task's alone.
        const bool notForConsumer = (!request.allowedModes.isEmpty() && !request.allowedModes.contains(tool.executionMode))
            || (tool.executionMode == worktreeMode && request.consumer != QStringLiteral("task"));
        if (notForConsumer) {
            offer.state = QStringLiteral("withheld");
            offer.reason = QStringLiteral("consumer");
            offer.detail = request.consumer;
        } else if (request.unavailableTools.contains(tool.id)) {
            offer.state = QStringLiteral("withheld");
            offer.reason = QStringLiteral("unavailable");
            offer.detail = request.unavailableTools.value(tool.id);
        } else if (request.unavailableFamilies.contains(tool.traits.family)) {
            offer.state = QStringLiteral("withheld");
            offer.reason = QStringLiteral("unavailable");
            offer.detail = request.unavailableFamilies.value(tool.traits.family);
        } else if (needsLibrary(tool.traits.family) && !request.hasLibrary) {
            offer.state = QStringLiteral("withheld");
            offer.reason = QStringLiteral("unavailable");
            offer.detail = QStringLiteral("This conversation has no Library.");
        } else if (tool.traits.family == QStringLiteral("git") && !request.gitRepository) {
            offer.state = QStringLiteral("withheld");
            offer.reason = QStringLiteral("unavailable");
            offer.detail = QStringLiteral("The Library isn't a Git repository.");
        } else if (!needed) {
            offer.state = QStringLiteral("withheld");
            offer.reason = QStringLiteral("unavailable");
            offer.detail = QStringLiteral("Not tied to any agent permission.");
        } else if (!needed->isEmpty() && !request.granted.contains(*needed)) {
            offer.state = QStringLiteral("withheld");
            offer.reason = QStringLiteral("permission");
            offer.detail = *needed;
        } else if (request.activated.contains(tool.id)) {
            offer.state = QStringLiteral("offered");
            offer.reason = QStringLiteral("activated");
        } else if (request.required.contains(tool.id)) {
            offer.state = QStringLiteral("offered");
            offer.reason = QStringLiteral("required");
        } else if (tool.traits.core && alwaysOn(tool.traits.family)) {
            offer.state = QStringLiteral("offered");
            offer.reason = QStringLiteral("core");
        } else if (request.askedFamilies.contains(tool.traits.family)) {
            offer.state = QStringLiteral("offered");
            offer.reason = QStringLiteral("asked");
        } else {
            offer.state = QStringLiteral("deferred");
            offer.reason = QStringLiteral("not_asked");
        }
        resolution.offers.append(offer);
        candidates.append(&tool);
    }

    // Budget: count and bytes. Defer the least central family first, one
    // tool at a time, its non-lead tools (Traits::lead) before its lead
    // ones, so a small profile keeps run_command without job_cancel.
    // Never a core, required or activated tool.
    const auto offeredCost = [&]() {
        qint64 bytes = 0;
        int count = 0;
        for (qsizetype index = 0; index < resolution.offers.size(); ++index) {
            if (resolution.offers.at(index).state == QStringLiteral("offered")) {
                bytes += presentedBytes(*candidates.at(index));
                ++count;
            }
        }
        return std::pair{bytes, count};
    };
    for (;;) {
        const auto [bytes, count] = offeredCost();
        if (bytes <= request.toolBudgetBytes && count <= request.maxTools) {
            break;
        }
        // The least central family asked for is deferred first.
        int best = -1;
        QString family;
        for (const Offer &offer : std::as_const(resolution.offers)) {
            if (offer.state == QStringLiteral("offered") && offer.reason == QStringLiteral("asked")
                && (best < 0 || deferralRank(offer.family) < best)) {
                best = deferralRank(offer.family);
                family = offer.family;
            }
        }
        if (best < 0) {
            break; // only core and activated tools left: those stay
        }
        // Within the family: a tool the message named stays longest, then a
        // lead tool; among equals the last in catalog order goes first.
        const auto keep = [&](qsizetype index) {
            return (request.preferred.contains(candidates.at(index)->id) ? 2 : 0) + (candidates.at(index)->traits.lead ? 1 : 0);
        };
        qsizetype victim = -1;
        for (qsizetype index = resolution.offers.size() - 1; index >= 0; --index) {
            const Offer &offer = resolution.offers.at(index);
            if (offer.state == QStringLiteral("offered") && offer.reason == QStringLiteral("asked") && offer.family == family
                && (victim < 0 || keep(index) < keep(victim))) {
                victim = index;
            }
        }
        resolution.offers[victim].state = QStringLiteral("deferred");
        resolution.offers[victim].reason = QStringLiteral("budget");
    }

    // tools_find whenever something can be found or explained.
    bool findable = false;
    for (const Offer &offer : std::as_const(resolution.offers)) {
        if (offer.state != QStringLiteral("offered") && offer.reason != QStringLiteral("consumer")) {
            findable = true;
            break;
        }
    }
    for (const Definition &tool : definitions()) {
        if (tool.executionMode == discoverMode) {
            Offer offer;
            offer.toolId = tool.id;
            offer.family = tool.traits.family;
            offer.state = findable ? QStringLiteral("offered") : QStringLiteral("deferred");
            offer.reason = findable ? QStringLiteral("core") : QStringLiteral("not_asked");
            resolution.offers.append(offer);
        }
    }
    return resolution;
}

QVariantList present(const QStringList &toolIds, bool guidance, bool examples)
{
    const QSet<QString> wanted(toolIds.cbegin(), toolIds.cend());
    QVariantList result;
    for (const Definition &tool : definitions()) {
        if (wanted.contains(tool.id)) {
            result.append(QVariantMap{
                {QStringLiteral("name"), tool.id},
                {QStringLiteral("description"), describe(tool, guidance, examples)},
                {QStringLiteral("parameters"), tool.schema},
            });
        }
    }
    return result;
}

QVariantMap discover(const Resolution &resolution, const QString &query, const QString &family, int limit)
{
    const QStringList terms = words(query);
    struct Scored
    {
        const Offer *offer;
        const Definition *tool;
        int score;
    };
    QList<Scored> scored;
    for (const Offer &offer : resolution.offers) {
        if (offer.reason == QStringLiteral("consumer") || offer.toolId == QStringLiteral("tools_find")) {
            continue;
        }
        const Definition *tool = findTool(offer.toolId);
        if (!tool || (!family.isEmpty() && tool->traits.family != family)) {
            continue;
        }
        const QString haystack = (tool->id + QLatin1Char(' ') + tool->name + QLatin1Char(' ') + tool->traits.family + QLatin1Char(' ')
                                  + tool->traits.useWhen + QLatin1Char(' ') + tool->description).toLower();
        int score = family.isEmpty() ? 0 : 1;
        for (const QString &term : terms) {
            if (tool->id.contains(term)) {
                score += 4;
            } else if (tool->traits.family.startsWith(term.left(4))) {
                score += 3;
            } else if (haystack.contains(term)) {
                score += 1;
            }
        }
        if (score > 0) {
            scored.append({&offer, tool, score});
        }
    }
    std::stable_sort(scored.begin(), scored.end(), [](const Scored &left, const Scored &right) { return left.score > right.score; });
    QVariantList matches;
    QStringList activated;
    for (const Scored &item : std::as_const(scored)) {
        if (matches.size() >= limit) {
            break;
        }
        QVariantMap match{
            {QStringLiteral("tool"), item.tool->id},
            {QStringLiteral("family"), item.tool->traits.family},
            {QStringLiteral("summary"), item.tool->traits.useWhen.isEmpty() ? item.tool->name : item.tool->traits.useWhen},
        };
        if (item.offer->state == QStringLiteral("withheld")) {
            match.insert(QStringLiteral("state"), QStringLiteral("unavailable"));
            match.insert(QStringLiteral("needs"), item.offer->reason == QStringLiteral("permission")
                ? QStringLiteral("the \"%1\" permission (%2), which a person turns on in the agent editor")
                      .arg(AgentPolicy::permissionTitle(item.offer->detail), item.offer->detail)
                : item.offer->detail);
        } else {
            match.insert(QStringLiteral("state"), item.offer->state == QStringLiteral("offered") ? QStringLiteral("already_offered") : QStringLiteral("activated"));
            if (item.offer->state != QStringLiteral("offered")) {
                activated.append(item.tool->id);
            }
        }
        matches.append(match);
    }
    return {
        {QStringLiteral("matches"), matches},
        {QStringLiteral("activated"), activated},
        {QStringLiteral("note"), activated.isEmpty()
             ? (matches.isEmpty() ? QStringLiteral("No tool matches. Try other words, or a family: read, search, edit, workspace, git, execute, verify, artifacts, skills, tasks, help.")
                                  : QStringLiteral("Nothing new to activate."))
             : QStringLiteral("The activated tools are available from your next step.")},
    };
}

QVariantList catalogEntries()
{
    QVariantList entries;
    for (const Definition &tool : definitions()) {
        const auto needed = requiredAgentPermission(tool.id);
        entries.append(QVariantMap{
            {QStringLiteral("id"), tool.id},
            {QStringLiteral("name"), tool.name},
            {QStringLiteral("description"), tool.description},
            {QStringLiteral("family"), tool.traits.family},
            {QStringLiteral("version"), tool.traits.version},
            {QStringLiteral("permission"), tool.permission},
            {QStringLiteral("executionMode"), tool.executionMode},
            {QStringLiteral("requiredPermission"), needed ? QVariant(*needed) : QVariant::fromValue(nullptr)},
            {QStringLiteral("sideEffects"), tool.traits.sideEffects},
            {QStringLiteral("concurrency"), tool.traits.concurrency},
            {QStringLiteral("latency"), tool.traits.latency},
            {QStringLiteral("idempotent"), tool.traits.idempotent},
            {QStringLiteral("core"), tool.traits.core},
            {QStringLiteral("undo"), tool.traits.undo},
            {QStringLiteral("provenance"), tool.traits.provenance},
            {QStringLiteral("useWhen"), tool.traits.useWhen},
            {QStringLiteral("avoidWhen"), tool.traits.avoidWhen},
            {QStringLiteral("example"), tool.traits.example},
            {QStringLiteral("schema"), tool.schema},
        });
    }
    return entries;
}

QList<Definition> discoveryTools()
{
    using namespace AITools::Input;
    QList<Definition> tools;
    tools.append({
        QStringLiteral("tools_find"),
        QStringLiteral("Find Tools"),
        QStringLiteral("Find a tool for something you can't do with the tools you have, and make it available for your next step. Also says when a tool exists but needs a permission."),
        readOnlyPermission, discoverMode,
        objectSchema(
            {
                {QStringLiteral("query"), stringSchema(1, 200, QStringLiteral("What you want to do, in a few words."))},
                {QStringLiteral("family"), stringSchema(0, 40, QStringLiteral("Optional: read, search, edit, workspace, git, execute, verify, artifacts, skills, tasks, help; \"\" for any."))},
            },
            {QStringLiteral("query"), QStringLiteral("family")}
        ),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, {QStringLiteral("query"), QStringLiteral("family")});
            return QVariantMap{
                {QStringLiteral("query"), stringField(map, QStringLiteral("query"), 1, 200, true)},
                {QStringLiteral("family"), stringField(map, QStringLiteral("family"), 0, 40, false, QString())},
            };
        },
        findTools,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("query"), QStringLiteral("family")}); },
        [](const QVariantMap &output) {
            return QVariantMap{
                {QStringLiteral("matchCount"), output.value(QStringLiteral("matches")).toList().size()},
                {QStringLiteral("activated"), output.value(QStringLiteral("activated"))},
            };
        },
    });
    applyTraits(tools, {
        {QStringLiteral("tools_find"), Traits{.family = QStringLiteral("discover"),
                                              .useWhen = QStringLiteral("None of your tools fits the step you need."),
                                              .avoidWhen = QStringLiteral("A tool you have already fits."),
                                              .example = QStringLiteral("{\"query\":\"run the tests\",\"family\":\"\"}"),
                                              .core = true}},
    });
    return tools;
}
}
