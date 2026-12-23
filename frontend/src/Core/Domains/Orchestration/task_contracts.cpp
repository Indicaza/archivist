#include "task_contracts.h"

#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Support/core_values.h"

#include <QStringList>
#include <QVariantList>
#include <cmath>
#include <functional>

namespace
{
// Validation that stops at the first problem and remembers where it was.
class Reader
{
public:
    explicit Reader(QString *error)
        : m_error(error)
    {
    }

    bool failed() const { return m_failed; }

    bool fail(const QString &path, const QString &problem)
    {
        if (!m_failed && m_error) {
            *m_error = QStringLiteral("%1 %2.").arg(path, problem);
        }
        m_failed = true;
        return false;
    }

    static bool isText(const QVariant &value) { return value.typeId() == QMetaType::QString; }
    static bool isList(const QVariant &value)
    {
        return value.typeId() == QMetaType::QVariantList || value.typeId() == QMetaType::QStringList;
    }
    static bool isMap(const QVariant &value) { return value.typeId() == QMetaType::QVariantMap; }
    static bool absent(const QVariant &value)
    {
        return !value.isValid() || value.typeId() == QMetaType::Nullptr;
    }

    std::optional<QString> text(const QVariant &value, const QString &path, int maximum, bool required)
    {
        if (absent(value)) {
            if (required) {
                fail(path, QStringLiteral("is required"));
                return std::nullopt;
            }
            return QString();
        }

        if (!isText(value)) {
            fail(path, QStringLiteral("must be text"));
            return std::nullopt;
        }

        const QString trimmed = value.toString().trimmed();

        if (required && trimmed.isEmpty()) {
            fail(path, QStringLiteral("is required"));
            return std::nullopt;
        }

        if (trimmed.size() > maximum) {
            fail(path, QStringLiteral("is longer than %1 characters").arg(maximum));
            return std::nullopt;
        }

        return trimmed;
    }

    // A list where each item goes through `item`; absent is an empty list.
    std::optional<QVariantList> list(
        const QVariant &value,
        const QString &path,
        int maximumItems,
        const std::function<std::optional<QVariant>(const QVariant &, const QString &)> &item
    )
    {
        if (absent(value)) {
            return QVariantList{};
        }

        if (!isList(value)) {
            fail(path, QStringLiteral("must be a list"));
            return std::nullopt;
        }

        const QVariantList items = value.toList();

        if (items.size() > maximumItems) {
            fail(path, QStringLiteral("has more than %1 items").arg(maximumItems));
            return std::nullopt;
        }

        QVariantList output;

        for (int index = 0; index < items.size(); ++index) {
            const auto checked = item(items.at(index), QStringLiteral("%1[%2]").arg(path).arg(index));
            if (!checked) {
                return std::nullopt;
            }
            output.append(*checked);
        }

        return output;
    }

    std::optional<QVariantList> texts(const QVariant &value, const QString &path, int maximumItems, int maximumLength)
    {
        return list(value, path, maximumItems, [&](const QVariant &item, const QString &itemPath) -> std::optional<QVariant> {
            const auto checked = text(item, itemPath, maximumLength, true);
            return checked ? std::optional<QVariant>(*checked) : std::nullopt;
        });
    }

    std::optional<QString> oneOf(const QVariant &value, const QString &path, const QStringList &options)
    {
        if (!isText(value) || !options.contains(value.toString())) {
            fail(path, QStringLiteral("must be one of %1").arg(options.join(QStringLiteral(", "))));
            return std::nullopt;
        }
        return value.toString();
    }

    std::optional<QVariant> wholeNumber(const QVariant &value, const QString &path, qlonglong minimum, qlonglong maximum)
    {
        if (absent(value)) {
            return QVariant::fromValue(nullptr);
        }

        bool numeric = false;
        switch (value.typeId()) {
        case QMetaType::Int:
        case QMetaType::UInt:
        case QMetaType::LongLong:
        case QMetaType::ULongLong:
        case QMetaType::Double:
            numeric = std::isfinite(value.toDouble());
            break;
        default:
            break;
        }

        const double number = value.toDouble();

        if (!numeric || std::floor(number) != number || number < double(minimum) || number > double(maximum)) {
            fail(path, QStringLiteral("must be a whole number from %1 to %2").arg(minimum).arg(maximum));
            return std::nullopt;
        }

        return QVariant(static_cast<qlonglong>(number));
    }

    // contract/version header: absent is fine, another contract or a newer
    // version is not.
    bool header(const QVariantMap &input, const QString &contract, int version)
    {
        const QVariant name = input.value(QStringLiteral("contract"));
        if (!absent(name) && name.toString() != contract) {
            return fail(QStringLiteral("contract"), QStringLiteral("must be \"%1\"").arg(contract));
        }

        const QVariant number = input.value(QStringLiteral("version"));
        if (!absent(number) && (number.toInt() < 1 || number.toInt() > version)) {
            return fail(
                QStringLiteral("version"),
                QStringLiteral("%1 is not supported (this Archivist reads up to %2)").arg(number.toString()).arg(version)
            );
        }

        return true;
    }

private:
    QString *m_error = nullptr;
    bool m_failed = false;
};

const QStringList referenceKinds{
    QStringLiteral("file"),
    QStringLiteral("artifact"),
    QStringLiteral("task"),
    QStringLiteral("decision"),
    QStringLiteral("note"),
    // A call the executor ran for this task (task_executor.h); ref is its
    // record id or call id. The runtime, not the model, decides whether it
    // matches. Text a read retrieved is cited as {kind: "artifact", ref:
    // "artifact:<record id>"}.
    QStringLiteral("tool_call"),
};

std::optional<QVariant> reference(Reader &reader, const QVariant &value, const QString &path)
{
    if (!Reader::isMap(value)) {
        reader.fail(path, QStringLiteral("must be an object"));
        return std::nullopt;
    }

    const QVariantMap input = value.toMap();
    const auto kind = reader.oneOf(input.value(QStringLiteral("kind")), path + QStringLiteral(".kind"), referenceKinds);
    if (!kind) {
        return std::nullopt;
    }
    const auto ref = reader.text(input.value(QStringLiteral("ref")), path + QStringLiteral(".ref"), 1000, true);
    if (!ref) {
        return std::nullopt;
    }
    const auto summary = reader.text(input.value(QStringLiteral("summary")), path + QStringLiteral(".summary"), 2000, false);
    if (!summary) {
        return std::nullopt;
    }

    // Optional: the exact text a claim rests on, which the runtime can look
    // for in the source it cites (task_executor.h provenance()).
    const auto excerpt = reader.text(input.value(QStringLiteral("excerpt")), path + QStringLiteral(".excerpt"), 2000, false);
    if (!excerpt) {
        return std::nullopt;
    }

    QVariantMap reference{
        {QStringLiteral("kind"), *kind},
        {QStringLiteral("ref"), *ref},
        {QStringLiteral("summary"), *summary},
    };
    if (!excerpt->isEmpty()) {
        reference.insert(QStringLiteral("excerpt"), *excerpt);
    }
    return reference;
}

QVariantMap withHeader(QVariantMap body, const QString &contract, int version)
{
    body.insert(QStringLiteral("contract"), contract);
    body.insert(QStringLiteral("version"), version);
    return body;
}
}

namespace TaskContracts
{
std::optional<QVariantMap> assignment(const QVariant &value, QString *error)
{
    Reader reader(error);

    if (!Reader::isMap(value)) {
        reader.fail(QStringLiteral("assignment"), QStringLiteral("must be an object"));
        return std::nullopt;
    }

    const QVariantMap input = value.toMap();
    if (!reader.header(input, assignmentContract, assignmentVersion)) {
        return std::nullopt;
    }

    QVariantMap output;
    auto keep = [&](const QString &key, const auto &checked) {
        if (checked) {
            output.insert(key, *checked);
        }
        return bool(checked);
    };

    const bool ok =
        keep(QStringLiteral("title"), reader.text(input.value(QStringLiteral("title")), QStringLiteral("title"), 200, true))
        && keep(
            QStringLiteral("objective"),
            reader.text(input.value(QStringLiteral("objective")), QStringLiteral("objective"), 20000, true)
        )
        && keep(QStringLiteral("context"), reader.texts(input.value(QStringLiteral("context")), QStringLiteral("context"), 50, 4000))
        && keep(
            QStringLiteral("references"),
            reader.list(
                input.value(QStringLiteral("references")),
                QStringLiteral("references"),
                50,
                [&](const QVariant &item, const QString &path) { return reference(reader, item, path); }
            )
        )
        && keep(
            QStringLiteral("constraints"),
            reader.texts(input.value(QStringLiteral("constraints")), QStringLiteral("constraints"), 50, 2000)
        )
        && keep(QStringLiteral("role"), reader.text(input.value(QStringLiteral("role")), QStringLiteral("role"), 500, false))
        && keep(
            QStringLiteral("ownership"),
            reader.texts(input.value(QStringLiteral("ownership")), QStringLiteral("ownership"), 50, 1000)
        )
        && keep(
            QStringLiteral("dependsOn"),
            reader.list(
                input.value(QStringLiteral("dependsOn")),
                QStringLiteral("dependsOn"),
                32,
                [&](const QVariant &item, const QString &path) -> std::optional<QVariant> {
                    if (!Reader::isText(item) || !CoreValues::isUuid(item.toString())) {
                        reader.fail(path, QStringLiteral("must be a task id"));
                        return std::nullopt;
                    }
                    return item;
                }
            )
        )
        && keep(
            QStringLiteral("capabilities"),
            reader.texts(input.value(QStringLiteral("capabilities")), QStringLiteral("capabilities"), 50, 200)
        )
        && keep(
            QStringLiteral("deliverables"),
            reader.list(
                input.value(QStringLiteral("deliverables")),
                QStringLiteral("deliverables"),
                20,
                [&](const QVariant &item, const QString &path) -> std::optional<QVariant> {
                    if (!Reader::isMap(item)) {
                        reader.fail(path, QStringLiteral("must be an object"));
                        return std::nullopt;
                    }
                    const QVariantMap deliverable = item.toMap();
                    const auto name =
                        reader.text(deliverable.value(QStringLiteral("name")), path + QStringLiteral(".name"), 200, true);
                    const auto kind = name ? reader.text(
                                                 deliverable.value(QStringLiteral("kind")),
                                                 path + QStringLiteral(".kind"),
                                                 100,
                                                 true
                                             )
                                           : std::nullopt;
                    const auto description = kind ? reader.text(
                                                        deliverable.value(QStringLiteral("description")),
                                                        path + QStringLiteral(".description"),
                                                        4000,
                                                        false
                                                    )
                                                  : std::nullopt;
                    if (!description) {
                        return std::nullopt;
                    }
                    return QVariantMap{
                        {QStringLiteral("name"), *name},
                        {QStringLiteral("kind"), *kind},
                        {QStringLiteral("description"), *description},
                    };
                }
            )
        )
        && keep(
            QStringLiteral("acceptanceCriteria"),
            reader.texts(
                input.value(QStringLiteral("acceptanceCriteria")),
                QStringLiteral("acceptanceCriteria"),
                30,
                2000
            )
        );

    if (!ok) {
        return std::nullopt;
    }

    if (output.value(QStringLiteral("acceptanceCriteria")).toList().isEmpty()) {
        reader.fail(QStringLiteral("acceptanceCriteria"), QStringLiteral("needs at least one criterion"));
        return std::nullopt;
    }

    // Permissions: absent or null inherits; otherwise known ids only.
    const QVariant permissions = input.value(QStringLiteral("permissions"));
    if (Reader::absent(permissions)) {
        output.insert(QStringLiteral("permissions"), QVariant::fromValue(nullptr));
    } else {
        const QStringList known = AgentPolicy::permissionIds();
        const auto list = reader.list(permissions, QStringLiteral("permissions"), 20, [&](const QVariant &item, const QString &path) -> std::optional<QVariant> {
            if (!Reader::isText(item) || !known.contains(item.toString())) {
                reader.fail(path, QStringLiteral("is not a known permission"));
                return std::nullopt;
            }
            return item;
        });
        if (!list) {
            return std::nullopt;
        }
        output.insert(QStringLiteral("permissions"), *list);
    }

    const QVariant budgetValue = input.value(QStringLiteral("budget"));
    QVariantMap budget{
        {QStringLiteral("limitMicros"), QVariant::fromValue(nullptr)},
        {QStringLiteral("maxAttempts"), QVariant::fromValue(nullptr)},
    };
    if (!Reader::absent(budgetValue)) {
        if (!Reader::isMap(budgetValue)) {
            reader.fail(QStringLiteral("budget"), QStringLiteral("must be an object"));
            return std::nullopt;
        }
        const QVariantMap given = budgetValue.toMap();
        const auto limit = reader.wholeNumber(
            given.value(QStringLiteral("limitMicros")),
            QStringLiteral("budget.limitMicros"),
            0,
            1'000'000'000'000LL
        );
        const auto attempts = limit ? reader.wholeNumber(
                                          given.value(QStringLiteral("maxAttempts")),
                                          QStringLiteral("budget.maxAttempts"),
                                          1,
                                          AgentPolicy::maximumAttempts
                                      )
                                    : std::nullopt;
        if (!attempts) {
            return std::nullopt;
        }
        budget.insert(QStringLiteral("limitMicros"), *limit);
        budget.insert(QStringLiteral("maxAttempts"), *attempts);
    }
    output.insert(QStringLiteral("budget"), budget);

    const QVariant review = input.value(QStringLiteral("reviewRequired"));
    if (!Reader::absent(review) && review.typeId() != QMetaType::Bool) {
        reader.fail(QStringLiteral("reviewRequired"), QStringLiteral("must be true or false"));
        return std::nullopt;
    }
    output.insert(QStringLiteral("reviewRequired"), review.toBool());

    return withHeader(output, assignmentContract, assignmentVersion);
}

std::optional<QVariantMap> result(const QVariant &value, QString *error)
{
    Reader reader(error);

    if (!Reader::isMap(value)) {
        reader.fail(QStringLiteral("result"), QStringLiteral("must be an object"));
        return std::nullopt;
    }

    const QVariantMap input = value.toMap();
    if (!reader.header(input, resultContract, resultVersion)) {
        return std::nullopt;
    }

    QVariantMap output;
    auto keep = [&](const QString &key, const auto &checked) {
        if (checked) {
            output.insert(key, *checked);
        }
        return bool(checked);
    };

    const bool ok =
        keep(QStringLiteral("summary"), reader.text(input.value(QStringLiteral("summary")), QStringLiteral("summary"), 20000, true))
        && keep(
            QStringLiteral("decisions"),
            reader.texts(input.value(QStringLiteral("decisions")), QStringLiteral("decisions"), 50, 4000)
        )
        && keep(
            QStringLiteral("artifacts"),
            reader.list(
                input.value(QStringLiteral("artifacts")),
                QStringLiteral("artifacts"),
                100,
                [&](const QVariant &item, const QString &path) { return reference(reader, item, path); }
            )
        )
        && keep(
            QStringLiteral("verification"),
            reader.list(
                input.value(QStringLiteral("verification")),
                QStringLiteral("verification"),
                50,
                [&](const QVariant &item, const QString &path) -> std::optional<QVariant> {
                    if (!Reader::isMap(item)) {
                        reader.fail(path, QStringLiteral("must be an object"));
                        return std::nullopt;
                    }
                    const QVariantMap check = item.toMap();
                    const auto name =
                        reader.text(check.value(QStringLiteral("check")), path + QStringLiteral(".check"), 1000, true);
                    const auto outcome = name ? reader.oneOf(
                                                    check.value(QStringLiteral("outcome")),
                                                    path + QStringLiteral(".outcome"),
                                                    {QStringLiteral("passed"), QStringLiteral("failed"), QStringLiteral("skipped")}
                                                )
                                              : std::nullopt;
                    const auto details = outcome ? reader.text(
                                                       check.value(QStringLiteral("details")),
                                                       path + QStringLiteral(".details"),
                                                       4000,
                                                       false
                                                   )
                                                 : std::nullopt;
                    if (!details) {
                        return std::nullopt;
                    }
                    return QVariantMap{
                        {QStringLiteral("check"), *name},
                        {QStringLiteral("outcome"), *outcome},
                        {QStringLiteral("details"), *details},
                    };
                }
            )
        )
        && keep(
            QStringLiteral("outstandingIssues"),
            reader.texts(input.value(QStringLiteral("outstandingIssues")), QStringLiteral("outstandingIssues"), 50, 4000)
        )
        && keep(
            QStringLiteral("followUps"),
            reader.texts(input.value(QStringLiteral("followUps")), QStringLiteral("followUps"), 50, 4000)
        )
        && keep(
            QStringLiteral("acceptance"),
            reader.list(
                input.value(QStringLiteral("acceptance")),
                QStringLiteral("acceptance"),
                30,
                [&](const QVariant &item, const QString &path) -> std::optional<QVariant> {
                    if (!Reader::isMap(item)) {
                        reader.fail(path, QStringLiteral("must be an object"));
                        return std::nullopt;
                    }
                    const QVariantMap entry = item.toMap();
                    const auto criterion = reader.text(
                        entry.value(QStringLiteral("criterion")),
                        path + QStringLiteral(".criterion"),
                        2000,
                        true
                    );
                    if (!criterion) {
                        return std::nullopt;
                    }
                    if (entry.value(QStringLiteral("met")).typeId() != QMetaType::Bool) {
                        reader.fail(path + QStringLiteral(".met"), QStringLiteral("must be true or false"));
                        return std::nullopt;
                    }
                    const auto evidence = reader.text(
                        entry.value(QStringLiteral("evidence")),
                        path + QStringLiteral(".evidence"),
                        4000,
                        false
                    );
                    if (!evidence) {
                        return std::nullopt;
                    }
                    return QVariantMap{
                        {QStringLiteral("criterion"), *criterion},
                        {QStringLiteral("met"), entry.value(QStringLiteral("met")).toBool()},
                        {QStringLiteral("evidence"), *evidence},
                    };
                }
            )
        );

    if (!ok) {
        return std::nullopt;
    }

    const QVariantList acceptance = output.value(QStringLiteral("acceptance")).toList();
    bool allMet = !acceptance.isEmpty();
    for (const QVariant &entry : acceptance) {
        allMet = allMet && entry.toMap().value(QStringLiteral("met")).toBool();
    }
    output.insert(QStringLiteral("acceptanceMet"), allMet);

    return withHeader(output, resultContract, resultVersion);
}

QString unansweredCriteria(const QVariantMap &assignment, const QVariantMap &result)
{
    QStringList answered;
    for (const QVariant &entry : result.value(QStringLiteral("acceptance")).toList()) {
        answered.append(entry.toMap().value(QStringLiteral("criterion")).toString());
    }

    QStringList missing;
    for (const QVariant &criterion : assignment.value(QStringLiteral("acceptanceCriteria")).toList()) {
        if (!answered.contains(criterion.toString())) {
            missing.append(QStringLiteral("\"%1\"").arg(criterion.toString()));
        }
    }

    if (missing.isEmpty()) {
        return {};
    }

    return QStringLiteral("The result does not say whether it meets %1.").arg(missing.join(QStringLiteral(", ")));
}
}
