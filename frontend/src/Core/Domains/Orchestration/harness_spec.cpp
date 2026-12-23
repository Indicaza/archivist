#include "harness_spec.h"

#include "agent_tasks.h"
#include "task_contracts.h"
#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"

#include <QHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <cmath>
#include <algorithm>
#include <functional>

namespace
{
struct Invalid
{
    QString message;
};

[[noreturn]] void invalid(const QString &path, const QString &message)
{
    throw Invalid{path.isEmpty() ? message : QStringLiteral("%1: %2").arg(path, message)};
}

bool isNull(const QVariant &value)
{
    return !value.isValid() || CoreValues::isNullish(value);
}

QVariantMap object(const QVariant &value, const QString &path, const QStringList &allowed)
{
    if (value.typeId() != QMetaType::QVariantMap) {
        invalid(path, QStringLiteral("expected an object"));
    }
    const QVariantMap map = value.toMap();
    for (auto key = map.constBegin(); key != map.constEnd(); ++key) {
        if (!allowed.contains(key.key())) {
            invalid(path.isEmpty() ? key.key() : path + QLatin1Char('.') + key.key(), QStringLiteral("unknown key"));
        }
    }
    return map;
}

QString handle(const QVariantMap &map, const QString &key, const QString &path)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$"));
    const QString value = map.value(key).toString();
    if (map.value(key).typeId() != QMetaType::QString || !pattern.match(value).hasMatch()) {
        invalid(path, QStringLiteral("expected lowercase letters, digits and -, up to 64 characters"));
    }
    return value;
}

QString text(const QVariantMap &map, const QString &key, const QString &path, bool required, int maximum = 200)
{
    const QVariant value = map.value(key);
    if (isNull(value)) {
        if (required) {
            invalid(path, QStringLiteral("required"));
        }
        return {};
    }
    if (value.typeId() != QMetaType::QString || value.toString().trimmed().isEmpty() || value.toString().size() > maximum) {
        invalid(path, QStringLiteral("expected text of 1 to %1 characters").arg(maximum));
    }
    return value.toString().trimmed();
}

int integer(const QVariantMap &map, const QString &key, const QString &path, int minimum, int maximum, int fallback)
{
    const QVariant value = map.value(key);
    if (isNull(value)) {
        return fallback;
    }
    bool ok = false;
    const double number = value.toDouble(&ok);
    if (!ok || value.typeId() == QMetaType::QString || value.typeId() == QMetaType::Bool || number != std::floor(number)
        || number < minimum || number > maximum) {
        invalid(path, QStringLiteral("expected a whole number from %1 to %2").arg(minimum).arg(maximum));
    }
    return int(number);
}

QVariant micros(const QVariantMap &map, const QString &key, const QString &path)
{
    const QVariant value = map.value(key);
    if (isNull(value)) {
        return QVariant::fromValue(nullptr);
    }
    bool ok = false;
    const double number = value.toDouble(&ok);
    if (!ok || value.typeId() == QMetaType::QString || value.typeId() == QMetaType::Bool || number != std::floor(number)
        || number < 0 || number > 1e12) {
        invalid(path, QStringLiteral("expected whole micro-USD of at least 0, or null"));
    }
    return qint64(number);
}

QStringList strings(const QVariantMap &map, const QString &key, const QString &path, int maximumItems = 32)
{
    const QVariant value = map.value(key);
    if (isNull(value)) {
        return {};
    }
    if (value.typeId() != QMetaType::QVariantList || value.toList().size() > maximumItems) {
        invalid(path, QStringLiteral("expected a list of at most %1 strings").arg(maximumItems));
    }
    QStringList list;
    int index = 0;
    for (const QVariant &item : value.toList()) {
        if (item.typeId() != QMetaType::QString || item.toString().trimmed().isEmpty() || item.toString().size() > 200) {
            invalid(QStringLiteral("%1[%2]").arg(path).arg(index), QStringLiteral("expected text of 1 to 200 characters"));
        }
        if (!list.contains(item.toString().trimmed())) {
            list.append(item.toString().trimmed());
        }
        ++index;
    }
    return list;
}

QVariantList toList(const QStringList &values)
{
    QVariantList list;
    for (const QString &value : values) {
        list.append(value);
    }
    return list;
}

QVariantMap parseMember(const QVariant &value, const QString &path, const QStringList &scopes)
{
    const QVariantMap map = object(
        value,
        path,
        {QStringLiteral("id"), QStringLiteral("name"), QStringLiteral("agentId"), QStringLiteral("agentVersion"),
         QStringLiteral("personality"), QStringLiteral("engine"), QStringLiteral("permissions"), QStringLiteral("memory"),
         QStringLiteral("budgetMicros"), QStringLiteral("maxAttempts")}
    );

    const QString id = handle(map, QStringLiteral("id"), path + QStringLiteral(".id"));
    QVariantMap member{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), text(map, QStringLiteral("name"), path + QStringLiteral(".name"), false, 120)},
    };
    if (member.value(QStringLiteral("name")).toString().isEmpty()) {
        member.insert(QStringLiteral("name"), id);
    }

    const bool existing = !isNull(map.value(QStringLiteral("agentId")));
    const bool built = !isNull(map.value(QStringLiteral("personality"))) || !isNull(map.value(QStringLiteral("engine")));
    if (existing == built) {
        invalid(path, QStringLiteral("give either agentId (an existing Agent) or personality and engine (an Agent the harness builds)"));
    }

    if (existing) {
        const QString agentId = map.value(QStringLiteral("agentId")).toString();
        if (!CoreValues::isUuid(agentId)) {
            invalid(path + QStringLiteral(".agentId"), QStringLiteral("expected an Agent id"));
        }
        member.insert(QStringLiteral("agentId"), agentId);
        member.insert(
            QStringLiteral("agentVersion"),
            isNull(map.value(QStringLiteral("agentVersion")))
                ? QVariant::fromValue(nullptr)
                : QVariant(integer(map, QStringLiteral("agentVersion"), path + QStringLiteral(".agentVersion"), 1, 1000000, 1))
        );
    } else {
        if (!isNull(map.value(QStringLiteral("agentVersion")))) {
            invalid(path + QStringLiteral(".agentVersion"), QStringLiteral("only an existing Agent (agentId) is locked by version"));
        }
        const QString personalityPath = path + QStringLiteral(".personality");
        const QVariantMap personality = object(
            map.value(QStringLiteral("personality")),
            personalityPath,
            {QStringLiteral("id"), QStringLiteral("version"), QStringLiteral("sha256")}
        );
        QVariantMap lockedPersonality{
            {QStringLiteral("id"), handle(personality, QStringLiteral("id"), personalityPath + QStringLiteral(".id"))},
            {QStringLiteral("version"),
             integer(personality, QStringLiteral("version"), personalityPath + QStringLiteral(".version"), 1, 1000000, 0)},
        };
        if (lockedPersonality.value(QStringLiteral("version")).toInt() == 0) {
            invalid(personalityPath + QStringLiteral(".version"), QStringLiteral("required: the version this harness was written for"));
        }
        const QString sha = personality.value(QStringLiteral("sha256")).toString();
        if (!isNull(personality.value(QStringLiteral("sha256")))) {
            static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
            if (!hex.match(sha).hasMatch()) {
                invalid(personalityPath + QStringLiteral(".sha256"), QStringLiteral("expected 64 lowercase hex characters"));
            }
            lockedPersonality.insert(QStringLiteral("sha256"), sha);
        }
        member.insert(QStringLiteral("personality"), lockedPersonality);

        const QString enginePath = path + QStringLiteral(".engine");
        const QVariantMap engine = object(
            map.value(QStringLiteral("engine")),
            enginePath,
            {QStringLiteral("provider"), QStringLiteral("model"), QStringLiteral("maxOutputTokens"), QStringLiteral("temperature")}
        );
        QVariantMap normalizedEngine{
            {QStringLiteral("provider"), text(engine, QStringLiteral("provider"), enginePath + QStringLiteral(".provider"), true, 40)},
            {QStringLiteral("model"), text(engine, QStringLiteral("model"), enginePath + QStringLiteral(".model"), true, 200)},
        };
        if (!isNull(engine.value(QStringLiteral("maxOutputTokens")))) {
            normalizedEngine.insert(
                QStringLiteral("maxOutputTokens"),
                integer(engine, QStringLiteral("maxOutputTokens"), enginePath + QStringLiteral(".maxOutputTokens"), 1, 200000, 0)
            );
        }
        if (!isNull(engine.value(QStringLiteral("temperature")))) {
            bool ok = false;
            const double temperature = engine.value(QStringLiteral("temperature")).toDouble(&ok);
            if (!ok || temperature < 0 || temperature > 2) {
                invalid(enginePath + QStringLiteral(".temperature"), QStringLiteral("expected a number from 0 to 2"));
            }
            normalizedEngine.insert(QStringLiteral("temperature"), temperature);
        }
        member.insert(QStringLiteral("engine"), normalizedEngine);
    }

    const QStringList permissions = strings(map, QStringLiteral("permissions"), path + QStringLiteral(".permissions"));
    for (qsizetype index = 0; index < permissions.size(); ++index) {
        if (!AgentPolicy::permissionIds().contains(permissions.at(index))) {
            invalid(
                QStringLiteral("%1.permissions[%2]").arg(path).arg(index),
                QStringLiteral("unknown permission (known: %1)").arg(AgentPolicy::permissionIds().join(QStringLiteral(", ")))
            );
        }
    }
    member.insert(QStringLiteral("permissions"), toList(permissions));

    QStringList memoryScopes;
    if (!isNull(map.value(QStringLiteral("memory")))) {
        const QVariantMap memory = object(map.value(QStringLiteral("memory")), path + QStringLiteral(".memory"), {QStringLiteral("libraries")});
        memoryScopes = strings(memory, QStringLiteral("libraries"), path + QStringLiteral(".memory.libraries"), 8);
        for (qsizetype index = 0; index < memoryScopes.size(); ++index) {
            if (!scopes.contains(memoryScopes.at(index))) {
                invalid(
                    QStringLiteral("%1.memory.libraries[%2]").arg(path).arg(index),
                    QStringLiteral("\"%1\" isn't declared under libraries").arg(memoryScopes.at(index))
                );
            }
        }
    }
    if (!memoryScopes.isEmpty() && !permissions.contains(AgentPolicy::libraryRead)) {
        invalid(path + QStringLiteral(".memory"), QStringLiteral("reading a Library needs the library.read permission"));
    }
    member.insert(QStringLiteral("memory"), QVariantMap{{QStringLiteral("libraries"), toList(memoryScopes)}});
    member.insert(QStringLiteral("budgetMicros"), micros(map, QStringLiteral("budgetMicros"), path + QStringLiteral(".budgetMicros")));
    member.insert(QStringLiteral("maxAttempts"), integer(map, QStringLiteral("maxAttempts"), path + QStringLiteral(".maxAttempts"), 1, AgentPolicy::maximumAttempts, 1));

    if (built) {
        const QString provider = member.value(QStringLiteral("engine")).toMap().value(QStringLiteral("provider")).toString();
        if (!AIProvider::isKnownProvider(provider)) {
            invalid(
                path + QStringLiteral(".engine.provider"),
                QStringLiteral("unknown provider \"%1\" (Archivist connects to: %2)").arg(provider, AIProvider::knownProviders().join(QStringLiteral(", ")))
            );
        }
        if (AIProvider::isPaid(provider)) {
            if (!permissions.contains(AgentPolicy::modelsPaid)) {
                invalid(path + QStringLiteral(".permissions"), QStringLiteral("a paid engine (%1) needs models.paid").arg(provider));
            }
            if (isNull(member.value(QStringLiteral("budgetMicros")))) {
                invalid(path + QStringLiteral(".budgetMicros"), QStringLiteral("a paid engine needs a budget"));
            }
        }
    }
    return member;
}

QVariantMap parseConnection(const QVariant &value, const QString &path, const QSet<QString> &members)
{
    const QVariantMap map = object(
        value,
        path,
        {QStringLiteral("from"), QStringLiteral("to"), QStringLiteral("kind"), QStringLiteral("capabilities"), QStringLiteral("share"),
         QStringLiteral("budgetMicros"), QStringLiteral("maxRounds")}
    );
    const QString from = handle(map, QStringLiteral("from"), path + QStringLiteral(".from"));
    const QString to = handle(map, QStringLiteral("to"), path + QStringLiteral(".to"));
    if (!members.contains(from)) {
        invalid(path + QStringLiteral(".from"), QStringLiteral("no member \"%1\"").arg(from));
    }
    if (!members.contains(to)) {
        invalid(path + QStringLiteral(".to"), QStringLiteral("no member \"%1\"").arg(to));
    }
    if (from == to) {
        invalid(path, QStringLiteral("a member can't connect to itself"));
    }
    const QString kind = text(map, QStringLiteral("kind"), path + QStringLiteral(".kind"), true, 40);
    if (kind == HarnessSpec::informs) {
        // Reserved: nothing acts on it yet, and a harness must not declare
        // a relationship the runtime would silently ignore.
        invalid(path + QStringLiteral(".kind"), QStringLiteral("informs is reserved and not executed in harness version 1; use delegates or reviews"));
    }
    if (kind != HarnessSpec::delegates && kind != HarnessSpec::reviews) {
        invalid(path + QStringLiteral(".kind"), QStringLiteral("expected delegates or reviews"));
    }
    QString share = text(map, QStringLiteral("share"), path + QStringLiteral(".share"), false, 40);
    if (share.isEmpty()) {
        share = QStringLiteral("result_and_evidence");
    }
    if (share != QStringLiteral("result") && share != QStringLiteral("result_and_evidence")) {
        invalid(path + QStringLiteral(".share"), QStringLiteral("expected result or result_and_evidence"));
    }
    if (kind != HarnessSpec::reviews && (!isNull(map.value(QStringLiteral("maxRounds"))) || !isNull(map.value(QStringLiteral("budgetMicros"))))) {
        invalid(path, QStringLiteral("maxRounds and budgetMicros apply to reviews connections"));
    }
    QVariantMap connection{
        {QStringLiteral("from"), from},
        {QStringLiteral("to"), to},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("capabilities"), toList(strings(map, QStringLiteral("capabilities"), path + QStringLiteral(".capabilities")))},
        {QStringLiteral("share"), share},
    };
    if (kind == HarnessSpec::reviews) {
        connection.insert(QStringLiteral("budgetMicros"), micros(map, QStringLiteral("budgetMicros"), path + QStringLiteral(".budgetMicros")));
        connection.insert(QStringLiteral("maxRounds"), integer(map, QStringLiteral("maxRounds"), path + QStringLiteral(".maxRounds"), 1, 3, 2));
    }
    return connection;
}

QStringList permissionsOf(const QVariantMap &member)
{
    QStringList list;
    for (const QVariant &item : member.value(QStringLiteral("permissions")).toList()) {
        list.append(item.toString());
    }
    return list;
}

QVariantMap parseSpec(const QVariant &value)
{
    const QVariantMap map = object(
        value,
        {},
        {QStringLiteral("contract"), QStringLiteral("version"), QStringLiteral("id"), QStringLiteral("revision"), QStringLiteral("title"),
         QStringLiteral("coordinator"), QStringLiteral("objective"), QStringLiteral("libraries"), QStringLiteral("limits"),
         QStringLiteral("members"), QStringLiteral("connections"), QStringLiteral("$schema"), QStringLiteral("description"),
         // A spec parse() already returned; the hash is computed again.
         QStringLiteral("specHash")}
    );

    if (!isNull(map.value(QStringLiteral("contract"))) && map.value(QStringLiteral("contract")).toString() != HarnessSpec::contractName) {
        invalid(QStringLiteral("contract"), QStringLiteral("expected \"%1\"").arg(HarnessSpec::contractName));
    }
    const int version = integer(map, QStringLiteral("version"), QStringLiteral("version"), 1, 1000, HarnessSpec::contractVersion);
    if (version > HarnessSpec::contractVersion) {
        invalid(QStringLiteral("version"), QStringLiteral("this build reads harness version %1 at most").arg(HarnessSpec::contractVersion));
    }

    QVariantMap spec{
        {QStringLiteral("contract"), HarnessSpec::contractName},
        {QStringLiteral("version"), HarnessSpec::contractVersion},
        {QStringLiteral("id"), handle(map, QStringLiteral("id"), QStringLiteral("id"))},
        {QStringLiteral("revision"), integer(map, QStringLiteral("revision"), QStringLiteral("revision"), 1, 1000000, 1)},
        {QStringLiteral("title"), text(map, QStringLiteral("title"), QStringLiteral("title"), false, 200)},
        {QStringLiteral("description"), text(map, QStringLiteral("description"), QStringLiteral("description"), false, 2000)},
    };

    // Memory scopes.
    QStringList scopes;
    QVariantMap libraries;
    if (!isNull(map.value(QStringLiteral("libraries")))) {
        if (map.value(QStringLiteral("libraries")).typeId() != QMetaType::QVariantMap) {
            invalid(QStringLiteral("libraries"), QStringLiteral("expected an object of scopes"));
        }
        const QVariantMap declared = map.value(QStringLiteral("libraries")).toMap();
        for (auto scope = declared.constBegin(); scope != declared.constEnd(); ++scope) {
            const QString path = QStringLiteral("libraries.") + scope.key();
            handle({{QStringLiteral("scope"), scope.key()}}, QStringLiteral("scope"), path);
            const QVariantMap entry = object(scope.value(), path, {QStringLiteral("description")});
            libraries.insert(scope.key(), QVariantMap{{QStringLiteral("description"), text(entry, QStringLiteral("description"), path + QStringLiteral(".description"), false, 500)}});
            scopes.append(scope.key());
        }
    }
    spec.insert(QStringLiteral("libraries"), libraries);

    // Members.
    const QVariant membersValue = map.value(QStringLiteral("members"));
    if (membersValue.typeId() != QMetaType::QVariantList || membersValue.toList().isEmpty()
        || membersValue.toList().size() > HarnessSpec::maximumMembers) {
        invalid(QStringLiteral("members"), QStringLiteral("expected 1 to %1 members").arg(HarnessSpec::maximumMembers));
    }
    QVariantList members;
    QSet<QString> memberIds;
    QHash<QString, QVariantMap> byId;
    int index = 0;
    for (const QVariant &item : membersValue.toList()) {
        const QString path = QStringLiteral("members[%1]").arg(index++);
        const QVariantMap member = parseMember(item, path, scopes);
        const QString id = member.value(QStringLiteral("id")).toString();
        if (memberIds.contains(id)) {
            invalid(path + QStringLiteral(".id"), QStringLiteral("\"%1\" is used twice").arg(id));
        }
        memberIds.insert(id);
        byId.insert(id, member);
        members.append(member);
    }
    spec.insert(QStringLiteral("members"), members);

    const QString coordinator = handle(map, QStringLiteral("coordinator"), QStringLiteral("coordinator"));
    if (!memberIds.contains(coordinator)) {
        invalid(QStringLiteral("coordinator"), QStringLiteral("no member \"%1\"").arg(coordinator));
    }
    spec.insert(QStringLiteral("coordinator"), coordinator);

    QString reason;
    const auto objective = TaskContracts::assignment(map.value(QStringLiteral("objective")), &reason);
    if (!objective) {
        invalid(QStringLiteral("objective"), reason);
    }
    spec.insert(QStringLiteral("objective"), *objective);

    // Connections.
    QVariantList connections;
    QSet<QString> seen;
    QHash<QString, QStringList> delegatesTo;
    QHash<QString, int> reviewers;
    QSet<QString> delegated;
    if (!isNull(map.value(QStringLiteral("connections")))) {
        if (map.value(QStringLiteral("connections")).typeId() != QMetaType::QVariantList
            || map.value(QStringLiteral("connections")).toList().size() > 64) {
            invalid(QStringLiteral("connections"), QStringLiteral("expected a list of at most 64 connections"));
        }
        index = 0;
        for (const QVariant &item : map.value(QStringLiteral("connections")).toList()) {
            const QString path = QStringLiteral("connections[%1]").arg(index++);
            const QVariantMap connection = parseConnection(item, path, memberIds);
            const QString from = connection.value(QStringLiteral("from")).toString();
            const QString to = connection.value(QStringLiteral("to")).toString();
            const QString kind = connection.value(QStringLiteral("kind")).toString();
            const QString key = from + QLatin1Char('>') + to + QLatin1Char(':') + kind;
            if (seen.contains(key)) {
                invalid(path, QStringLiteral("%1 %2 %3 is listed twice").arg(from, kind, to));
            }
            seen.insert(key);
            if (kind == HarnessSpec::delegates) {
                if (to == coordinator) {
                    invalid(path + QStringLiteral(".to"), QStringLiteral("the coordinator receives the objective; nobody delegates to it"));
                }
                if (!permissionsOf(byId.value(from)).contains(AgentPolicy::tasksDelegate)) {
                    invalid(path, QStringLiteral("%1 delegates but lacks the tasks.delegate permission").arg(from));
                }
                for (const QString &permission : permissionsOf(byId.value(to))) {
                    if (!permissionsOf(byId.value(from)).contains(permission)) {
                        invalid(path, QStringLiteral("%1 holds %2, which its delegator %3 doesn't; delegation can't widen permissions").arg(to, permission, from));
                    }
                }
                delegatesTo[from].append(to);
                delegated.insert(to);
            } else if (kind == HarnessSpec::reviews) {
                if (++reviewers[to] > 1) {
                    invalid(path, QStringLiteral("%1 already has a reviewer").arg(to));
                }
                for (const QString &permission : permissionsOf(byId.value(from))) {
                    if (!permissionsOf(byId.value(to)).contains(permission)) {
                        invalid(path, QStringLiteral("reviewer %1 holds %2, which the reviewed %3 doesn't; a review runs within the reviewed task's permissions").arg(from, permission, to));
                    }
                }
            }
            connections.append(connection);
        }
    }
    for (auto reviewed = reviewers.constBegin(); reviewed != reviewers.constEnd(); ++reviewed) {
        if (!delegated.contains(reviewed.key())) {
            invalid(QStringLiteral("connections"), QStringLiteral("%1 is reviewed but nobody delegates to it").arg(reviewed.key()));
        }
    }

    // Money follows the work: a delegate is paid from its delegator's cap and
    // a reviewer from the reviewed task's, so whoever is above a member that
    // may spend needs a budget too, even when its own model is free. (The
    // coordinator has the run's.)
    const auto mayUsePaid = [](const QVariantMap &member) {
        return permissionsOf(member).contains(AgentPolicy::modelsPaid);
    };
    for (const QVariant &item : members) {
        const QVariantMap member = item.toMap();
        const QString id = member.value(QStringLiteral("id")).toString();
        if (id != coordinator && mayUsePaid(member) && member.value(QStringLiteral("budgetMicros")).toLongLong() <= 0) {
            invalid(
                QStringLiteral("members"),
                QStringLiteral("%1 may use paid models (models.paid), so it needs budgetMicros, which also pays for its reviews and delegates").arg(id)
            );
        }
    }

    // Delegation must be acyclic (depth-first, three colours).
    QHash<QString, int> state;
    std::function<void(const QString &)> visit = [&](const QString &id) {
        state[id] = 1;
        for (const QString &next : delegatesTo.value(id)) {
            if (state.value(next) == 1) {
                invalid(QStringLiteral("connections"), QStringLiteral("delegation loops through %1 and %2").arg(id, next));
            }
            if (state.value(next) == 0) {
                visit(next);
            }
        }
        state[id] = 2;
    };
    for (const QString &id : memberIds) {
        if (state.value(id) == 0) {
            visit(id);
        }
    }
    spec.insert(QStringLiteral("connections"), connections);

    QVariantMap limits;
    if (!isNull(map.value(QStringLiteral("limits")))) {
        limits = object(map.value(QStringLiteral("limits")), QStringLiteral("limits"), {QStringLiteral("budgetMicros"), QStringLiteral("maxTasks")});
    }
    spec.insert(
        QStringLiteral("limits"),
        QVariantMap{
            {QStringLiteral("budgetMicros"), micros(limits, QStringLiteral("budgetMicros"), QStringLiteral("limits.budgetMicros"))},
            {QStringLiteral("maxTasks"), integer(limits, QStringLiteral("maxTasks"), QStringLiteral("limits.maxTasks"), 1, 64, 16)},
        }
    );

    // Money composes downward: the run's cap bounds the objective, and no
    // member asks for more than the run has.
    const QVariant runBudget = spec.value(QStringLiteral("limits")).toMap().value(QStringLiteral("budgetMicros"));
    bool paid = false;
    for (const QVariant &item : members) {
        const QVariantMap member = item.toMap();
        paid = paid
            || (member.contains(QStringLiteral("engine"))
                && AIProvider::isPaid(member.value(QStringLiteral("engine")).toMap().value(QStringLiteral("provider")).toString()));
        if (!isNull(runBudget) && !isNull(member.value(QStringLiteral("budgetMicros")))
            && member.value(QStringLiteral("budgetMicros")).toLongLong() > runBudget.toLongLong()) {
            invalid(
                QStringLiteral("members"),
                QStringLiteral("%1 asks for %2 micro-USD per task, more than the run's %3")
                    .arg(member.value(QStringLiteral("id")).toString())
                    .arg(member.value(QStringLiteral("budgetMicros")).toLongLong())
                    .arg(runBudget.toLongLong())
            );
        }
    }
    if (paid && isNull(runBudget)) {
        invalid(QStringLiteral("limits.budgetMicros"), QStringLiteral("a harness with a paid engine needs a budget for the run"));
    }
    const QVariant objectiveBudget = objective->value(QStringLiteral("budget")).toMap().value(QStringLiteral("limitMicros"));
    if (!isNull(objectiveBudget) && (isNull(runBudget) || objectiveBudget.toLongLong() > runBudget.toLongLong())) {
        invalid(
            QStringLiteral("objective.budget.limitMicros"),
            QStringLiteral("the objective's cap can't exceed limits.budgetMicros (set the run's cap there)")
        );
    }

    // The graph must run as written: every member is reachable from the
    // coordinator, and the deepest task fits Archivist's nesting limit.
    const QHash<QString, int> depths = HarnessSpec::taskDepths(spec);
    for (const QString &id : memberIds) {
        if (!depths.contains(id)) {
            invalid(QStringLiteral("members"), QStringLiteral("%1 is never reached: nobody delegates to it or reviews someone who is").arg(id));
        }
    }
    const int maxDepth = AgentTasks::limits().maxDepth;
    for (auto depth = depths.constBegin(); depth != depths.constEnd(); ++depth) {
        if (depth.value() > maxDepth) {
            invalid(
                QStringLiteral("connections"),
                QStringLiteral("%1's tasks would sit %2 levels below the objective; Archivist nests tasks at most %3 deep")
                    .arg(depth.key())
                    .arg(depth.value())
                    .arg(maxDepth)
            );
        }
    }

    return spec;
}
}

namespace HarnessSpec
{
std::optional<QVariantMap> parse(const QVariant &value, QString *error)
{
    try {
        QVariantMap spec = parseSpec(value);
        spec.insert(QStringLiteral("specHash"), JsonValues::sha256Hex(JsonValues::toJson(spec)));
        return spec;
    } catch (const Invalid &issue) {
        if (error) {
            *error = issue.message;
        }
        return std::nullopt;
    }
}

std::optional<QVariantMap> parseJson(const QByteArray &json, QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (!document.isObject()) {
        if (error) {
            *error = parseError.error == QJsonParseError::NoError
                ? QStringLiteral("A harness file holds one JSON object.")
                : QStringLiteral("Not valid JSON: %1 at offset %2.").arg(parseError.errorString()).arg(parseError.offset);
        }
        return std::nullopt;
    }
    return parse(document.object().toVariantMap(), error);
}

QVariantMap member(const QVariantMap &spec, const QString &memberId)
{
    for (const QVariant &item : spec.value(QStringLiteral("members")).toList()) {
        if (item.toMap().value(QStringLiteral("id")).toString() == memberId) {
            return item.toMap();
        }
    }
    return {};
}

QVariantList connectionsFrom(const QVariantMap &spec, const QString &memberId, const QString &kind)
{
    QVariantList list;
    for (const QVariant &item : spec.value(QStringLiteral("connections")).toList()) {
        const QVariantMap connection = item.toMap();
        if (connection.value(QStringLiteral("from")).toString() == memberId
            && (kind.isEmpty() || connection.value(QStringLiteral("kind")).toString() == kind)) {
            list.append(connection);
        }
    }
    return list;
}

QVariantList connectionsTo(const QVariantMap &spec, const QString &memberId, const QString &kind)
{
    QVariantList list;
    for (const QVariant &item : spec.value(QStringLiteral("connections")).toList()) {
        const QVariantMap connection = item.toMap();
        if (connection.value(QStringLiteral("to")).toString() == memberId
            && (kind.isEmpty() || connection.value(QStringLiteral("kind")).toString() == kind)) {
            list.append(connection);
        }
    }
    return list;
}

std::optional<QVariantMap> reviewerOf(const QVariantMap &spec, const QString &memberId)
{
    const QVariantList list = connectionsTo(spec, memberId, reviews);
    return list.isEmpty() ? std::nullopt : std::optional<QVariantMap>(list.first().toMap());
}

int delegationDepth(const QVariantMap &spec, const QString &memberId)
{
    int deepest = 0;
    for (const QVariant &item : connectionsFrom(spec, memberId, delegates)) {
        deepest = std::max(deepest, 1 + delegationDepth(spec, item.toMap().value(QStringLiteral("to")).toString()));
    }
    return deepest;
}

QHash<QString, int> taskDepths(const QVariantMap &spec)
{
    // Longest delegation path from the coordinator (the graph is acyclic),
    // then reviewers one level below what they review.
    QHash<QString, int> depths;
    std::function<void(const QString &, int)> walk = [&](const QString &id, int depth) {
        if (depths.contains(id) && depths.value(id) >= depth) {
            return;
        }
        depths.insert(id, depth);
        for (const QVariant &item : connectionsFrom(spec, id, delegates)) {
            walk(item.toMap().value(QStringLiteral("to")).toString(), depth + 1);
        }
    };
    walk(spec.value(QStringLiteral("coordinator")).toString(), 0);
    const QHash<QString, int> delegated = depths;
    for (auto entry = delegated.constBegin(); entry != delegated.constEnd(); ++entry) {
        if (const auto connection = reviewerOf(spec, entry.key())) {
            const QString reviewer = connection->value(QStringLiteral("from")).toString();
            depths.insert(reviewer, std::max(depths.value(reviewer, 0), entry.value() + 1));
        }
    }
    return depths;
}
}
