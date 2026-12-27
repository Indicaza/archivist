#include "agent_policy.h"

#include "agent_schemas.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QVariantList>
#include <cmath>

namespace
{
struct Permission
{
    QString id;
    QString title;
    QString summary;
};

const QList<Permission> &permissions()
{
    static const QList<Permission> list{
        {AgentPolicy::libraryRead, QStringLiteral("Read the Library"), QStringLiteral("Read files in the task's Library.")},
        {AgentPolicy::libraryProposeEdits, QStringLiteral("Propose edits"), QStringLiteral("Propose file edits for a person to approve.")},
        {AgentPolicy::workspaceArrange, QStringLiteral("Arrange the workspace"), QStringLiteral("Arrange panels and layouts.")},
        {AgentPolicy::studioEdit,
         QStringLiteral("Edit drafts"),
         QStringLiteral("From a conversation, create and change the open draft: a swarm in the Studio, or an agent in the agent editor. You save.")},
        {AgentPolicy::tasksDelegate,
         QStringLiteral("Assign tasks"),
         QStringLiteral("Assign tasks to other Agents, from a conversation or from its own task.")},
        {AgentPolicy::labExperiment,
         QStringLiteral("Run experiments"),
         QStringLiteral("Design, start and read Intelligence Lab experiments with free scripted models. Paid runs and higher limits stay with you.")},
        {AgentPolicy::codeExecute,
         QStringLiteral("Run commands"),
         QStringLiteral("Build, test and run project commands in the Library's folder, offline and sandboxed. Results are recorded.")},
        {AgentPolicy::codeNetwork,
         QStringLiteral("Network for commands"),
         QStringLiteral("Let a command reach the network when it asks, to fetch packages for example. It can then send anything it can read.")},
        {AgentPolicy::codeUnsandboxed,
         QStringLiteral("Run without a sandbox"),
         QStringLiteral("Where this computer has no sandbox (Windows, for one), run build and test commands with your account's full access to files "
                        "and the network. Only for projects you trust.")},
        {AgentPolicy::codeWorktree,
         QStringLiteral("Work on its own branch"),
         QStringLiteral("In a delegated task, make a Git worktree and branch of its own, change files there without asking and commit there. It never pushes or merges.")},
        {AgentPolicy::capabilitiesDevelop,
         QStringLiteral("Improve skills"),
         QStringLiteral("Review how tools and skills are doing and write candidate skills for requests you approved. A candidate is tested in the Lab and used only once you promote it.")},
        {AgentPolicy::integrationsUse,
         QStringLiteral("Use connected tools"),
         QStringLiteral("Call tools of the MCP servers you connected. Only tools a server marks read-only, or that you allowed by name, are available.")},
        {AgentPolicy::modelsPaid, QStringLiteral("Use paid models"), QStringLiteral("Send requests to a provider that bills for them.")},
    };
    return list;
}

void fail(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
}

std::optional<QStringList> permissionList(const QVariant &value, const QString &key, QString *error)
{
    if (value.typeId() != QMetaType::QVariantList && value.typeId() != QMetaType::QStringList) {
        fail(error, QStringLiteral("Policy %1 must be a list of permission ids.").arg(key));
        return std::nullopt;
    }

    const QStringList known = AgentPolicy::permissionIds();
    QStringList result;

    for (const QVariant &item : value.toList()) {
        const QString id = item.toString().trimmed();

        if (!AgentSchemas::isString(item) || !known.contains(id)) {
            fail(error, QStringLiteral("Unknown permission \"%1\".").arg(item.toString()));
            return std::nullopt;
        }

        if (!result.contains(id)) {
            result.append(id);
        }
    }

    // Catalog order, so equal policies serialize identically.
    QStringList ordered;
    for (const QString &id : known) {
        if (result.contains(id)) {
            ordered.append(id);
        }
    }

    return ordered;
}

std::optional<QVariant> integerIn(const QVariant &value, qlonglong minimum, qlonglong maximum, bool nullable)
{
    if (nullable && AgentSchemas::isNull(value)) {
        return QVariant::fromValue(nullptr);
    }

    if (!AgentSchemas::isNumber(value)) {
        return std::nullopt;
    }

    const double number = value.toDouble();

    if (std::floor(number) != number || number < double(minimum) || number > double(maximum)) {
        return std::nullopt;
    }

    return QVariant(static_cast<qlonglong>(number));
}

QVariantList toList(const QStringList &values)
{
    QVariantList list;
    for (const QString &value : values) {
        list.append(value);
    }
    return list;
}

bool approvalsWithinPermissions(const QVariantMap &policy, QString *error)
{
    const QStringList granted = policy.value(QStringLiteral("permissions")).toStringList();

    for (const QString &id : policy.value(QStringLiteral("approvalRequired")).toStringList()) {
        if (!granted.contains(id)) {
            fail(error, QStringLiteral("\"%1\" needs approval but is not one of the Agent's permissions.").arg(id));
            return false;
        }
    }

    return true;
}
}

namespace AgentPolicy
{
QStringList permissionIds()
{
    QStringList ids;
    for (const Permission &permission : permissions()) {
        ids.append(permission.id);
    }
    return ids;
}

QVariantList permissionCatalog()
{
    const QStringList usual = defaults().value(QStringLiteral("permissions")).toStringList();
    QVariantList catalog;
    for (const Permission &permission : permissions()) {
        catalog.append(QVariantMap{
            {QStringLiteral("id"), permission.id},
            {QStringLiteral("title"), permission.title},
            {QStringLiteral("summary"), permission.summary},
            {QStringLiteral("onByDefault"), usual.contains(permission.id)},
        });
    }
    return catalog;
}

QString permissionTitle(const QString &id)
{
    for (const Permission &permission : permissions()) {
        if (permission.id == id) {
            return permission.title;
        }
    }
    return id;
}

QVariantMap defaults()
{
    return {
        {QStringLiteral("permissions"), toList({libraryRead, libraryProposeEdits, workspaceArrange, studioEdit, modelsPaid})},
        {QStringLiteral("approvalRequired"), QVariantList{}},
        {QStringLiteral("taskBudgetMicros"), QVariant::fromValue(nullptr)},
        {QStringLiteral("maxAttempts"), 2},
        {QStringLiteral("maxDelegationDepth"), 0},
        {QStringLiteral("maxDelegatedTasks"), 0},
    };
}

std::optional<QVariantMap> normalize(const QVariant &value, bool partial, QString *error)
{
    if (value.typeId() != QMetaType::QVariantMap) {
        fail(error, QStringLiteral("An Agent policy must be an object."));
        return std::nullopt;
    }

    const QVariantMap input = value.toMap();
    QVariantMap output;

    for (const QString &key : {QStringLiteral("permissions"), QStringLiteral("approvalRequired")}) {
        if (!input.contains(key)) {
            continue;
        }

        const auto list = permissionList(input.value(key), key, error);
        if (!list) {
            return std::nullopt;
        }
        output.insert(key, toList(*list));
    }

    struct Bound
    {
        QString key;
        qlonglong minimum;
        qlonglong maximum;
        bool nullable;
    };

    for (const Bound &bound : {
             Bound{QStringLiteral("taskBudgetMicros"), 0, 1'000'000'000'000LL, true},
             Bound{QStringLiteral("maxAttempts"), 1, maximumAttempts, false},
             Bound{QStringLiteral("maxDelegationDepth"), 0, maximumDelegationDepth, false},
             Bound{QStringLiteral("maxDelegatedTasks"), 0, maximumDelegatedTasks, false},
         }) {
        if (!input.contains(bound.key)) {
            continue;
        }

        const auto number = integerIn(input.value(bound.key), bound.minimum, bound.maximum, bound.nullable);
        if (!number) {
            fail(error, QStringLiteral("Policy %1 must be a whole number from %2 to %3.")
                            .arg(bound.key)
                            .arg(bound.minimum)
                            .arg(bound.maximum));
            return std::nullopt;
        }
        output.insert(bound.key, *number);
    }

    if (!partial) {
        const QVariantMap required = defaults();

        for (auto entry = required.constBegin(); entry != required.constEnd(); ++entry) {
            if (!output.contains(entry.key())) {
                fail(error, QStringLiteral("Policy %1 is missing.").arg(entry.key()));
                return std::nullopt;
            }
        }

        if (!approvalsWithinPermissions(output, error)) {
            return std::nullopt;
        }
    }

    return output;
}

std::optional<QVariantMap> merged(const QVariantMap &current, const QVariantMap &update, QString *error)
{
    QVariantMap result = current;

    for (auto entry = update.constBegin(); entry != update.constEnd(); ++entry) {
        result.insert(entry.key(), entry.value());
    }

    // A permission taken away is no longer one that needs approval.
    if (update.contains(QStringLiteral("permissions")) && !update.contains(QStringLiteral("approvalRequired"))) {
        const QStringList granted = result.value(QStringLiteral("permissions")).toStringList();
        QStringList kept;
        for (const QString &id : result.value(QStringLiteral("approvalRequired")).toStringList()) {
            if (granted.contains(id)) {
                kept.append(id);
            }
        }
        result.insert(QStringLiteral("approvalRequired"), toList(kept));
    }

    return normalize(result, false, error);
}

QVariantMap fromStored(const QVariant &value)
{
    const QVariantMap stored = QJsonDocument::fromJson(value.toString().toUtf8()).object().toVariantMap();
    const auto partial = normalize(stored, true);

    if (!partial) {
        return defaults();
    }

    const auto whole = merged(defaults(), *partial);
    return whole ? *whole : defaults();
}
}
