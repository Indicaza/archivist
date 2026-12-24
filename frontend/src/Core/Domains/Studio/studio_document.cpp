#include "studio_document.h"

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Agents/agent_commands.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_schemas.h"
#include "Core/Domains/Agents/personality_assets.h"
#include "Core/Domains/Agents/personality_extensions.h"
#include "Core/Domains/Models/model_prices.h"
#include "Core/Domains/Orchestration/harness_spec.h"
#include "Core/Support/core_values.h"

#include <QHash>
#include <QSet>
#include "Core/Support/json_values.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QPointF>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <functional>

namespace
{
using Map = QVariantMap;
using List = QVariantList;

const QString kHarness = QStringLiteral("harness");
const QString kPersonalities = QStringLiteral("personalities");
const QString kSketch = QStringLiteral("sketch");
const QString kVariants = QStringLiteral("variants");
const QString kPresentation = QStringLiteral("presentation");
const QString kIdentities = QStringLiteral("identities");
constexpr const char *kMemberIdentityPrefix = "member:";
// {scope: [{name, text}]}: the files a scope's Library starts with in the
// lab. Test data only; never part of the definition.
const QString kFixtures = QStringLiteral("fixtures");
const int kFixtureFiles = 20;
const int kFixtureBytes = 200000;
const QString kMembers = QStringLiteral("members");
const QString kConnections = QStringLiteral("connections");

const QString kStarterObjectiveTitle = QStringLiteral("Try the team");
const QString kStarterObjective = QStringLiteral("Say in two or three sentences what you would each do on a small piece of work.");
const QString kStarterCriterion = QStringLiteral("The answer says who does what");

const QString kDefaultProvider = QStringLiteral("openai");
const QString kDefaultModel = QStringLiteral("gpt-6.1-terra");
constexpr qint64 kDefaultMemberBudget = 200000;
constexpr qint64 kDefaultRunBudget = 500000;

// Where new agents go, in world units (multiples of the grid step).
constexpr double kColumnGap = 40.0; // even in grid steps, so centred rows stay on lines
constexpr double kRowGap = 25.0;
// More workers than this under one manager wrap onto another row.
constexpr int kWidestTeam = 5;

bool isNull(const QVariant &value)
{
    return !value.isValid() || value.isNull() || value.typeId() == QMetaType::Nullptr;
}

bool isMap(const QVariant &value) { return value.typeId() == QMetaType::QVariantMap; }
bool isList(const QVariant &value) { return value.typeId() == QMetaType::QVariantList || value.typeId() == QMetaType::QStringList; }

const QRegularExpression &handlePattern()
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$"));
    return pattern;
}

QString slug(const QString &name, const QString &fallback)
{
    QString out;
    for (const QChar c : name.toLower()) {
        if ((c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9'))) {
            out.append(c);
        } else if (!out.isEmpty() && !out.endsWith(QLatin1Char('-'))) {
            out.append(QLatin1Char('-'));
        }
    }
    while (out.endsWith(QLatin1Char('-'))) {
        out.chop(1);
    }
    out = out.left(40);
    while (out.endsWith(QLatin1Char('-'))) {
        out.chop(1);
    }
    return out.isEmpty() ? fallback : out;
}

QString uniqueHandle(const QString &wanted, const QStringList &taken)
{
    if (!taken.contains(wanted)) {
        return wanted;
    }
    for (int suffix = 2;; ++suffix) {
        const QString candidate = QStringLiteral("%1-%2").arg(wanted.left(58)).arg(suffix);
        if (!taken.contains(candidate)) {
            return candidate;
        }
    }
}

QString oneLine(const QString &text)
{
    return text.simplified();
}

double snapped(double value)
{
    return std::round(value / StudioDocument::gridStep) * StudioDocument::gridStep;
}

Map harnessOf(const Map &document) { return document.value(kHarness).toMap(); }
List membersOf(const Map &document) { return harnessOf(document).value(kMembers).toList(); }
List executableConnections(const Map &document) { return harnessOf(document).value(kConnections).toList(); }
List sketchedConnections(const Map &document) { return document.value(kSketch).toMap().value(kConnections).toList(); }

Map withHarness(Map document, const Map &harness)
{
    document.insert(kHarness, harness);
    return document;
}

Map withMembers(const Map &document, const List &members)
{
    Map harness = harnessOf(document);
    harness.insert(kMembers, members);
    return withHarness(document, harness);
}

Map withExecutableConnections(const Map &document, const List &connections)
{
    Map harness = harnessOf(document);
    harness.insert(kConnections, connections);
    return withHarness(document, harness);
}

Map withSketchedConnections(Map document, const List &connections)
{
    Map sketch = document.value(kSketch).toMap();
    sketch.insert(kConnections, connections);
    document.insert(kSketch, sketch);
    return document;
}

int memberIndex(const List &members, const QString &id)
{
    for (int index = 0; index < members.size(); ++index) {
        if (members.at(index).toMap().value(QStringLiteral("id")).toString() == id) {
            return index;
        }
    }
    return -1;
}

QString memberName(const Map &document, const QString &id)
{
    const Map member = StudioDocument::member(document, id);
    const QString name = member.value(QStringLiteral("name")).toString();
    return name.isEmpty() ? id : name;
}

QString personalityIdOf(const Map &member)
{
    return member.value(QStringLiteral("personality")).toMap().value(QStringLiteral("id")).toString();
}

QString connectionId(const Map &connection)
{
    return QStringLiteral("%1->%2:%3").arg(
        connection.value(QStringLiteral("from")).toString(),
        connection.value(QStringLiteral("to")).toString(),
        connection.value(QStringLiteral("kind")).toString());
}

bool isExecutableKind(const QString &kind)
{
    return kind == HarnessSpec::delegates || kind == HarnessSpec::reviews;
}

QStringList stringList(const QVariant &value)
{
    QStringList out;
    for (const QVariant &item : value.toList()) {
        out.append(item.toString());
    }
    return out;
}

List toList(const QStringList &values)
{
    List out;
    for (const QString &value : values) {
        out.append(value);
    }
    return out;
}

Map nodePositions(const Map &document)
{
    return document.value(kPresentation).toMap().value(QStringLiteral("nodes")).toMap();
}

Map withNodePositions(Map document, const Map &nodes)
{
    Map presentation = document.value(kPresentation).toMap();
    presentation.insert(QStringLiteral("nodes"), nodes);
    document.insert(kPresentation, presentation);
    return document;
}

// Where every agent goes when placed like an org chart: whoever starts on
// top, the agents they give work to centred underneath, and a reviewer
// under the work it checks. Left to right follows the order work passes
// between them. Agents nobody gives work to wait in a row at the bottom.
class OrgChart
{
public:
    explicit OrgChart(const Map &document) : m_ids(StudioDocument::memberIds(document))
    {
        for (const QVariant &item : StudioDocument::connections(document)) {
            const Map connection = item.toMap();
            const QString from = connection.value(QStringLiteral("from")).toString();
            const QString to = connection.value(QStringLiteral("to")).toString();
            const QString kind = connection.value(QStringLiteral("kind")).toString();
            if (kind == HarnessSpec::delegates) {
                m_team[from].append(to);
            } else if (kind == HarnessSpec::reviews) {
                m_reviewers[to].append(from);
                m_after[from].append(to);
            } else {
                m_after[to].append(from);
            }
        }
        m_root = harnessOf(document).value(QStringLiteral("coordinator")).toString();
    }

    QHash<QString, QPointF> positions()
    {
        if (m_ids.contains(m_root)) {
            claim(m_root);
            place(m_root, 0, 0);
        }
        // Teams the coordinator doesn't reach yet stand below the chart,
        // and agents on their own after them.
        double left = 0;
        const double top = m_at.isEmpty() ? 0 : bottom() + kRowGap;
        for (const bool leading : {true, false}) {
            for (const QString &id : m_ids) {
                if (m_claimed.contains(id) || (leading && !leads(id))) {
                    continue;
                }
                claim(id);
                const double wide = width(id);
                m_loose.append(id);
                place(id, left + wide / 2, top);
                left += wide;
            }
        }
        const double shiftX = left / 2;
        for (const QString &id : std::as_const(m_loose)) {
            shift(id, -shiftX);
        }
        return centred();
    }

private:
    // On top of a team of its own: gives work, and gets none.
    bool leads(const QString &id) const
    {
        if (m_team.value(id).isEmpty()) {
            return false;
        }
        for (const QStringList &team : m_team) {
            if (team.contains(id)) {
                return false;
            }
        }
        return true;
    }

    // Breadth first, so everyone hangs under their most senior manager.
    void claim(const QString &root)
    {
        m_claimed.insert(root);
        QStringList frontier{root};
        while (!frontier.isEmpty()) {
            const QString id = frontier.takeFirst();
            QStringList team;
            for (const QString &next : m_team.value(id)) {
                if (m_ids.contains(next) && !m_claimed.contains(next)) {
                    m_claimed.insert(next);
                    team.append(next);
                }
            }
            m_under[id] = inWorkingOrder(team);
            frontier += m_under.value(id);
            if (frontier.isEmpty()) {
                // A reviewer nobody gives work to hangs under the work it checks.
                for (const QString &reviewed : m_ids) {
                    for (const QString &reviewer : m_reviewers.value(reviewed)) {
                        if (m_claimed.contains(reviewed) && m_ids.contains(reviewer) && !m_claimed.contains(reviewer)) {
                            m_claimed.insert(reviewer);
                            m_under[reviewed].append(reviewer);
                            frontier.append(reviewer);
                        }
                    }
                }
            }
        }
    }

    // Teammates whose work comes first stand to the left, and a reviewer
    // stands right after what it reviews.
    QStringList inWorkingOrder(const QStringList &team) const
    {
        QStringList ordered;
        QSet<QString> seen;
        const std::function<void(const QString &)> add = [&](const QString &id) {
            if (seen.contains(id)) {
                return;
            }
            seen.insert(id);
            for (const QString &before : m_after.value(id)) {
                if (team.contains(before)) {
                    add(before);
                }
            }
            ordered.append(id);
            for (const QString &reviewer : m_reviewers.value(id)) {
                if (team.contains(reviewer)) {
                    add(reviewer);
                }
            }
        };
        for (const QString &id : team) {
            add(id);
        }
        return ordered;
    }

    // A big team of plain workers wraps; one with teams of its own can't.
    bool wraps(const QString &id) const
    {
        const QStringList under = m_under.value(id);
        return under.size() > kWidestTeam && std::all_of(under.begin(), under.end(), [this](const QString &one) { return m_under.value(one).isEmpty(); });
    }

    // Full rows of `columns`, staggered so a line passes between two cards.
    static int columnsFor(qsizetype size) { return size > 8 ? kWidestTeam : int(size + 1) / 2; }

    double width(const QString &id) const
    {
        if (wraps(id)) {
            return (columnsFor(m_under.value(id).size()) + 0.5) * kColumnGap;
        }
        double wide = 0;
        for (const QString &one : m_under.value(id)) {
            wide += width(one);
        }
        return std::max(wide, kColumnGap);
    }

    void place(const QString &id, double x, double y)
    {
        m_at.insert(id, {x, y});
        const QStringList under = m_under.value(id);
        if (wraps(id)) {
            const int columns = columnsFor(under.size());
            const double left = x - (columns - 0.5) * kColumnGap / 2;
            for (int index = 0; index < under.size(); ++index) {
                const int row = index / columns;
                place(under.at(index), left + (index % columns + (row % 2 ? 0.5 : 0)) * kColumnGap, y + (row + 1) * kRowGap);
            }
            return;
        }
        double wide = 0;
        for (const QString &one : under) {
            wide += width(one);
        }
        double left = x - wide / 2;
        for (const QString &one : under) {
            const double room = width(one);
            place(one, left + room / 2, y + kRowGap);
            left += room;
        }
    }

    void shift(const QString &id, double dx)
    {
        m_at[id].rx() += dx;
        for (const QString &one : m_under.value(id)) {
            shift(one, dx);
        }
    }

    double bottom() const
    {
        double y = -1e18;
        for (const QPointF &at : m_at) {
            y = std::max(y, at.y());
        }
        return y;
    }

    // Up and down, the middle of the chart is the origin. Everything lands
    // on the grid's lines.
    QHash<QString, QPointF> centred() const
    {
        const double middle = m_at.isEmpty() ? 0 : snapped(bottom() / 2);
        QHash<QString, QPointF> out;
        for (auto at = m_at.constBegin(); at != m_at.constEnd(); ++at) {
            out.insert(at.key(), {snapped(at->x()), snapped(at->y() - middle)});
        }
        return out;
    }

    QStringList m_ids;
    QString m_root;
    QHash<QString, QStringList> m_team;      // who each agent gives work to
    QHash<QString, QStringList> m_reviewers; // who checks each agent
    QHash<QString, QStringList> m_after;     // whose work each agent waits for
    QHash<QString, QStringList> m_under;     // who stands beneath whom
    QSet<QString> m_claimed;
    QStringList m_loose;
    QHash<QString, QPointF> m_at;
};

QHash<QString, QPointF> arranged(const Map &document)
{
    return OrgChart(document).positions();
}

// A free place for one more agent beside the ones already placed.
QPointF freePlace(const Map &document)
{
    const Map nodes = nodePositions(document);
    if (nodes.isEmpty()) {
        return {0, 0};
    }
    double right = -1e9;
    double top = 1e9;
    double bottom = -1e9;
    for (auto node = nodes.constBegin(); node != nodes.constEnd(); ++node) {
        const Map at = node.value().toMap();
        right = std::max(right, at.value(QStringLiteral("x")).toDouble());
        top = std::min(top, at.value(QStringLiteral("y")).toDouble());
        bottom = std::max(bottom, at.value(QStringLiteral("y")).toDouble());
    }
    Q_UNUSED(top)
    return {snapped(right + kColumnGap), snapped(bottom)};
}

// A new agent's behaviour: neutral unless given (AGENTS.md, "Defaults").
Map personalityFor(const QString &name, const QString &role, const QString &summary, const QString &text, const QString &instructions)
{
    Map personality{
        {QStringLiteral("version"), 1},
        {QStringLiteral("title"), name},
        {QStringLiteral("role"), role},
        {QStringLiteral("text"), text},
        {QStringLiteral("instructions"), instructions},
    };
    if (!summary.isEmpty()) {
        personality.insert(QStringLiteral("summary"), summary);
    }
    return personality;
}

QString personalityFile(const QString &id, const Map &personality)
{
    QString out = QStringLiteral("---\nid: %1\nversion: %2\n").arg(id).arg(std::max(1, personality.value(QStringLiteral("version")).toInt()));
    for (const QString &key : {QStringLiteral("title"), QStringLiteral("role"), QStringLiteral("summary")}) {
        const QString value = oneLine(personality.value(key).toString());
        if (!value.isEmpty()) {
            out.append(QStringLiteral("%1: %2\n").arg(key, value));
        }
    }
    const Map extensions = personality.value(QStringLiteral("extensions")).toMap();
    if (!extensions.isEmpty()) {
        out.append(QStringLiteral("extensions: %1\n").arg(QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(extensions)).toJson(QJsonDocument::Compact))));
    }
    out.append(QStringLiteral("---\n"));
    // Both sections always, so the file says which text is which.
    out.append(QStringLiteral("# Personality\n"));
    const QString text = personality.value(QStringLiteral("text")).toString().trimmed();
    if (!text.isEmpty()) {
        out.append(text + QLatin1Char('\n'));
    }
    out.append(QStringLiteral("# Instructions\n"));
    const QString instructions = personality.value(QStringLiteral("instructions")).toString().trimmed();
    if (!instructions.isEmpty()) {
        out.append(instructions + QLatin1Char('\n'));
    }
    return out;
}

// Which part of an agent a harness path such as "engine.model" belongs to.
QString fieldOfPath(const QString &path)
{
    if (path.startsWith(QStringLiteral("engine")) || path.startsWith(QStringLiteral("agent"))) {
        return QStringLiteral("engine");
    }
    if (path.startsWith(QStringLiteral("personality"))) {
        return QStringLiteral("personality");
    }
    if (path.startsWith(QStringLiteral("memory"))) {
        return QStringLiteral("memory");
    }
    if (path.startsWith(QStringLiteral("permissions")) || path.startsWith(QStringLiteral("budgetMicros")) || path.startsWith(QStringLiteral("maxAttempts"))) {
        return QStringLiteral("tools");
    }
    return {};
}

Map issue(const QString &severity, const QString &target, const QString &path, const QString &message, const QString &hint = {})
{
    return {
        {QStringLiteral("severity"), severity},
        {QStringLiteral("target"), target},
        {QStringLiteral("path"), path},
        {QStringLiteral("message"), message},
        {QStringLiteral("hint"), hint},
    };
}

// A next step for the runtime's most common refusals.
QString hintFor(const QString &message)
{
    static const QList<std::pair<QString, QString>> hints{
        {QStringLiteral("needs models.paid"), QStringLiteral("Turn on paid models under Allowed to, or pick a local model.")},
        {QStringLiteral("needs a budget"), QStringLiteral("Set a spending limit for this agent in the Selection tab.")},
        {QStringLiteral("needs budgetMicros"), QStringLiteral("Set a spending limit for this agent in the Selection tab.")},
        {QStringLiteral("lacks the tasks.delegate"), QStringLiteral("Turn on handing out work under Allowed to, for the agent that does it.")},
        {QStringLiteral("can't widen permissions"), QStringLiteral("Allow the agent that gives the work the same thing, or turn it off for the one that receives it.")},
        {QStringLiteral("within the reviewed task's permissions"), QStringLiteral("Allow the reviewed agent the same thing, or turn it off for the reviewer.")},
        {QStringLiteral("is never reached"), QStringLiteral("Nobody gives this agent work yet. Draw a line to it from another agent, or remove it.")},
        {QStringLiteral("nobody delegates to it"), QStringLiteral("Have an agent give it work first: a review checks work that was handed out.")},
        {QStringLiteral("already has a reviewer"), QStringLiteral("Keep one reviewer per agent.")},
        {QStringLiteral("delegation loops"), QStringLiteral("Remove one of the lines in the loop.")},
        {QStringLiteral("the coordinator receives the objective"), QStringLiteral("Reverse the line, or let another agent start.")},
        {QStringLiteral("isn't declared under libraries"), QStringLiteral("Add that memory scope to the swarm, or remove it from the agent.")},
        {QStringLiteral("needs the library.read"), QStringLiteral("Turn on reading the Library under Allowed to.")},
        {QStringLiteral("unknown provider"), QStringLiteral("Pick a model from a provider Archivist is connected to.")},
        {QStringLiteral("not reachable"), QStringLiteral("Have an agent give it work, or remove it.")},
        {QStringLiteral("nobody reaches"), QStringLiteral("Have an agent give it work, or remove it.")},
    };
    for (const auto &[needle, hint] : hints) {
        if (message.contains(needle)) {
            return hint;
        }
    }
    return {};
}

// "members[2].engine.model: expected text" -> an issue on that agent.
Map issueFromSpecError(const Map &document, const QString &error)
{
    const qsizetype colon = error.indexOf(QStringLiteral(": "));
    const QString path = colon > 0 ? error.left(colon) : QString();
    const QString message = colon > 0 ? error.mid(colon + 2) : error;
    QString target = QStringLiteral("@swarm");

    static const QRegularExpression memberPath(QStringLiteral("^members\\[(\\d+)\\](?:\\.(.+))?$"));
    static const QRegularExpression connectionPath(QStringLiteral("^connections\\[(\\d+)\\](?:\\.(.+))?$"));
    if (const auto match = memberPath.match(path); match.hasMatch()) {
        const List members = membersOf(document);
        const int index = match.captured(1).toInt();
        if (index < members.size()) {
            const QString id = members.at(index).toMap().value(QStringLiteral("id")).toString();
            const QString field = fieldOfPath(match.captured(2));
            target = field.isEmpty() ? QStringLiteral("@%1").arg(id) : QStringLiteral("@%1.%2").arg(id, field);
        }
    } else if (const auto connection = connectionPath.match(path); connection.hasMatch()) {
        const List connections = executableConnections(document);
        const int index = connection.captured(1).toInt();
        if (index < connections.size()) {
            const Map item = connections.at(index).toMap();
            target = QStringLiteral("@%1").arg(connectionId(item));
        }
    } else {
        // Whole-harness rules name the member in the message.
        for (const QString &id : StudioDocument::memberIds(document)) {
            if (message.startsWith(id + QLatin1Char(' ')) || message.contains(QStringLiteral(" %1 ").arg(id))) {
                target = QStringLiteral("@%1").arg(id);
                break;
            }
        }
    }
    QString sentence = message;
    if (!sentence.isEmpty()) {
        sentence[0] = sentence.at(0).toUpper();
    }
    if (!sentence.endsWith(QLatin1Char('.'))) {
        sentence.append(QLatin1Char('.'));
    }
    return issue(QStringLiteral("error"), target, path, sentence, hintFor(message));
}

QString variantKey(const QString &member, const QString &field)
{
    return member + QLatin1Char('.') + field;
}

StudioCommands::Result refused(const QString &code, const QString &message)
{
    StudioCommands::Result result;
    result.code = code;
    result.message = message;
    return result;
}

StudioCommands::Result done(const Map &document, const QString &summary, const QStringList &touched = {})
{
    StudioCommands::Result result;
    result.ok = true;
    result.document = document;
    result.summary = summary;
    result.touched = touched;
    return result;
}

QString text(const Map &command, const QString &key)
{
    return command.value(key).toString();
}

// Renames a member everywhere it is referred to.
Map renameEverywhere(Map document, const QString &from, const QString &to)
{
    Map harness = harnessOf(document);
    List members = harness.value(kMembers).toList();
    Map personalities = document.value(kPersonalities).toMap();
    for (QVariant &item : members) {
        Map member = item.toMap();
        if (member.value(QStringLiteral("id")).toString() != from) {
            continue;
        }
        member.insert(QStringLiteral("id"), to);
        // Its own personality follows it; a shared one keeps its name.
        Map personality = member.value(QStringLiteral("personality")).toMap();
        if (personality.value(QStringLiteral("id")).toString() == from && !personalities.contains(to)) {
            int users = 0;
            for (const QVariant &other : std::as_const(members)) {
                users += personalityIdOf(other.toMap()) == from ? 1 : 0;
            }
            if (users <= 1) {
                personalities.insert(to, personalities.take(from));
                personality.insert(QStringLiteral("id"), to);
                member.insert(QStringLiteral("personality"), personality);
            }
        }
        item = member;
    }
    harness.insert(kMembers, members);
    if (harness.value(QStringLiteral("coordinator")).toString() == from) {
        harness.insert(QStringLiteral("coordinator"), to);
    }
    const auto renameIn = [&](List connections) {
        for (QVariant &item : connections) {
            Map connection = item.toMap();
            for (const QString &end : {QStringLiteral("from"), QStringLiteral("to")}) {
                if (connection.value(end).toString() == from) {
                    connection.insert(end, to);
                }
            }
            item = connection;
        }
        return connections;
    };
    harness.insert(kConnections, renameIn(harness.value(kConnections).toList()));
    document.insert(kHarness, harness);
    document.insert(kPersonalities, personalities);
    document = withSketchedConnections(document, renameIn(sketchedConnections(document)));

    Map variants = document.value(kVariants).toMap();
    for (const QString &key : variants.keys()) {
        if (key.startsWith(from + QLatin1Char('.'))) {
            variants.insert(to + key.mid(from.size()), variants.take(key));
        }
    }
    document.insert(kVariants, variants);

    // The identity follows the member: a rename keeps its history.
    Map identities = document.value(kIdentities).toMap();
    if (identities.contains(from)) {
        identities.insert(to, identities.take(from));
    }
    document.insert(kIdentities, identities);

    Map nodes = nodePositions(document);
    if (nodes.contains(from)) {
        nodes.insert(to, nodes.take(from));
    }
    return withNodePositions(document, nodes);
}

// Sets one of a member's text fields (personality, role, summary).
Map withFieldText(Map document, const QString &memberId, const QString &field, const QString &value)
{
    const Map member = StudioDocument::member(document, memberId);
    const QString personalityId = personalityIdOf(member);
    Map personalities = document.value(kPersonalities).toMap();
    Map personality = personalities.value(personalityId).toMap();
    personality.insert(field == QStringLiteral("personality") ? QStringLiteral("text") : field, value);
    personalities.insert(personalityId, personality);
    document.insert(kPersonalities, personalities);
    return document;
}

struct FoundConnection
{
    bool found = false;
    bool sketched = false;
    int index = -1;
    Map connection;
};

FoundConnection findConnection(const Map &document, const QString &reference)
{
    QString id = reference.startsWith(QLatin1Char('@')) ? reference.mid(1) : reference;
    if (!id.contains(QLatin1Char(':'))) {
        // "from->to" names the only relationship between the two.
        QStringList matches;
        for (const QVariant &item : StudioDocument::connections(document)) {
            const QString candidate = item.toMap().value(QStringLiteral("id")).toString();
            if (candidate.startsWith(id + QLatin1Char(':'))) {
                matches.append(candidate);
            }
        }
        if (matches.size() == 1) {
            id = matches.first();
        }
    }
    FoundConnection found;
    const List executable = executableConnections(document);
    for (int index = 0; index < executable.size(); ++index) {
        if (connectionId(executable.at(index).toMap()) == id) {
            return {true, false, index, executable.at(index).toMap()};
        }
    }
    const List sketched = sketchedConnections(document);
    for (int index = 0; index < sketched.size(); ++index) {
        if (connectionId(sketched.at(index).toMap()) == id) {
            return {true, true, index, sketched.at(index).toMap()};
        }
    }
    return found;
}

QString relationshipWords(const Map &document, const Map &connection)
{
    return QStringLiteral("%1 %2 %3").arg(
        memberName(document, connection.value(QStringLiteral("from")).toString()),
        connection.value(QStringLiteral("kind")).toString(),
        memberName(document, connection.value(QStringLiteral("to")).toString()));
}

Map removeConnectionAt(const Map &document, const FoundConnection &found)
{
    List connections = found.sketched ? sketchedConnections(document) : executableConnections(document);
    connections.removeAt(found.index);
    return found.sketched ? withSketchedConnections(document, connections) : withExecutableConnections(document, connections);
}

Map appendConnection(const Map &document, const Map &connection)
{
    if (isExecutableKind(connection.value(QStringLiteral("kind")).toString())) {
        List connections = executableConnections(document);
        Map clean = connection;
        clean.remove(QStringLiteral("note"));
        if (clean.value(QStringLiteral("kind")).toString() != HarnessSpec::reviews) {
            clean.remove(QStringLiteral("maxRounds"));
            clean.remove(QStringLiteral("budgetMicros"));
        }
        connections.append(clean);
        return withExecutableConnections(document, connections);
    }
    List connections = sketchedConnections(document);
    Map sketched{
        {QStringLiteral("from"), connection.value(QStringLiteral("from"))},
        {QStringLiteral("to"), connection.value(QStringLiteral("to"))},
        {QStringLiteral("kind"), connection.value(QStringLiteral("kind"))},
    };
    if (!text(connection, QStringLiteral("note")).isEmpty()) {
        sketched.insert(QStringLiteral("note"), connection.value(QStringLiteral("note")));
    }
    connections.append(sketched);
    return withSketchedConnections(document, connections);
}

bool connectionExists(const Map &document, const QString &from, const QString &to, const QString &kind)
{
    return findConnection(document, QStringLiteral("%1->%2:%3").arg(from, to, kind)).found;
}

// Adds a permission to a member when it lacks it; reports whether it did.
bool grant(List &members, const QString &memberId, const QString &permission)
{
    const int index = memberIndex(members, memberId);
    if (index < 0) {
        return false;
    }
    Map member = members.at(index).toMap();
    QStringList permissions = stringList(member.value(QStringLiteral("permissions")));
    if (permissions.contains(permission)) {
        return false;
    }
    permissions.append(permission);
    member.insert(QStringLiteral("permissions"), toList(permissions));
    members[index] = member;
    return true;
}

bool numberValue(const QVariant &value, double *out)
{
    if (value.typeId() == QMetaType::QString || value.typeId() == QMetaType::Bool || isNull(value)) {
        return false;
    }
    bool ok = false;
    *out = value.toDouble(&ok);
    return ok && std::isfinite(*out);
}

// ---- the commands ----------------------------------------------------------

using Result = StudioCommands::Result;

Result agentAdd(const Map &document, const Map &command)
{
    const QString name = oneLine(text(command, QStringLiteral("name")));
    QString id = text(command, QStringLiteral("id")).trimmed();
    if (name.isEmpty() && id.isEmpty()) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A new agent needs a name."));
    }
    if (name.size() > AgentSchemas::maximumNameLength) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("An agent's name can be %1 characters at most.").arg(AgentSchemas::maximumNameLength));
    }
    const QStringList taken = StudioDocument::memberIds(document);
    if (taken.size() >= HarnessSpec::maximumMembers) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A swarm holds %1 agents at most.").arg(HarnessSpec::maximumMembers));
    }
    if (id.isEmpty()) {
        id = uniqueHandle(slug(name, QStringLiteral("agent")), taken + document.value(kPersonalities).toMap().keys());
    } else if (!handlePattern().match(id).hasMatch()) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("An agent id is lowercase letters, digits and -, up to 64 characters."));
    } else if (taken.contains(id)) {
        return refused(QStringLiteral("DUPLICATE"), QStringLiteral("There is already an agent \"%1\".").arg(id));
    }
    const QString display = name.isEmpty() ? id : name;

    const QString provider = text(command, QStringLiteral("provider")).isEmpty() ? kDefaultProvider : text(command, QStringLiteral("provider")).trimmed();
    const QString model = text(command, QStringLiteral("model")).isEmpty() ? kDefaultModel : text(command, QStringLiteral("model")).trimmed();
    QStringList permissions = stringList(command.value(QStringLiteral("permissions")));
    const QStringList scopes = stringList(command.value(QStringLiteral("libraries")));
    if (!command.contains(QStringLiteral("permissions")) && AIProvider::isPaid(provider)) {
        permissions.append(AgentPolicy::modelsPaid);
    }
    if (!scopes.isEmpty() && !permissions.contains(AgentPolicy::libraryRead)) {
        permissions.append(AgentPolicy::libraryRead);
    }

    // A saved Agent joins as itself: its definition stays in that Agent,
    // and the swarm only narrows what it may do here.
    const QString bound = text(command, QStringLiteral("agentId")).trimmed();
    if (!bound.isEmpty()) {
        if (!CoreValues::isUuid(bound)) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("agentId must be a saved Agent's id."));
        }
        for (const QVariant &item : membersOf(document)) {
            if (item.toMap().value(QStringLiteral("agentId")).toString() == bound) {
                return refused(QStringLiteral("DUPLICATE"), QStringLiteral("%1 is already in this swarm.").arg(display));
            }
        }
        Map member{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), display},
            {QStringLiteral("agentId"), bound},
            {QStringLiteral("permissions"), toList(permissions)},
        };
        if (!scopes.isEmpty()) {
            member.insert(QStringLiteral("memory"), Map{{QStringLiteral("libraries"), toList(scopes)}});
        }
        Map next = withMembers(document, membersOf(document) + List{member});
        Map harness = harnessOf(next);
        if (taken.isEmpty() || command.value(QStringLiteral("coordinator")).toBool() || !taken.contains(harness.value(QStringLiteral("coordinator")).toString())) {
            harness.insert(QStringLiteral("coordinator"), id);
            next = withHarness(next, harness);
        }
        Map nodes = nodePositions(next);
        const QPointF at = freePlace(document);
        nodes.insert(id, Map{{QStringLiteral("x"), at.x()}, {QStringLiteral("y"), at.y()}});
        next = withNodePositions(next, nodes);
        return done(next, QStringLiteral("Added %1").arg(display), {QStringLiteral("@%1").arg(id)});
    }

    Map member{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), display},
        {QStringLiteral("personality"), Map{{QStringLiteral("id"), id}, {QStringLiteral("version"), 1}}},
        {QStringLiteral("engine"), Map{{QStringLiteral("provider"), provider}, {QStringLiteral("model"), model}, {QStringLiteral("maxOutputTokens"), 8000}}},
        {QStringLiteral("permissions"), toList(permissions)},
        {QStringLiteral("budgetMicros"), kDefaultMemberBudget},
    };
    if (!scopes.isEmpty()) {
        member.insert(QStringLiteral("memory"), Map{{QStringLiteral("libraries"), toList(scopes)}});
    }

    Map next = document;
    List members = membersOf(document);
    members.append(member);
    next = withMembers(next, members);

    Map personalities = next.value(kPersonalities).toMap();
    personalities.insert(id, personalityFor(display, oneLine(text(command, QStringLiteral("role"))), oneLine(text(command, QStringLiteral("summary"))), text(command, QStringLiteral("personality")).trimmed(), text(command, QStringLiteral("instructions")).trimmed()));
    next.insert(kPersonalities, personalities);

    Map harness = harnessOf(next);
    if (members.size() == 1 || command.value(QStringLiteral("coordinator")).toBool()
        || !taken.contains(harness.value(QStringLiteral("coordinator")).toString())) {
        harness.insert(QStringLiteral("coordinator"), id);
        next = withHarness(next, harness);
    }

    double x = 0;
    double y = 0;
    QPointF at = freePlace(document);
    if (numberValue(command.value(QStringLiteral("x")), &x) && numberValue(command.value(QStringLiteral("y")), &y)) {
        at = QPointF(x, y);
    }
    Map nodes = nodePositions(next);
    nodes.insert(id, Map{{QStringLiteral("x"), at.x()}, {QStringLiteral("y"), at.y()}});
    next = withNodePositions(next, nodes);

    return done(next, QStringLiteral("Added %1").arg(display), {QStringLiteral("@%1").arg(id)});
}

// Personality extensions of an agent built here, through the same Agent
// commands a saved Agent's editor uses (trait.set, trait.reset,
// extension.enable, preset.apply), so both validate alike.
Result agentTune(const Map &document, const Map &command)
{
    const QString id = text(command, QStringLiteral("id"));
    const List members = membersOf(document);
    const int index = memberIndex(members, id);
    if (index < 0) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no agent \"%1\".").arg(id));
    }
    const Map member = members.at(index).toMap();
    const QString name = memberName(document, id);
    if (!member.value(QStringLiteral("agentId")).toString().isEmpty()) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("%1 is a saved Agent: tune it in its own editor, which this inspector shows.").arg(name));
    }
    QVariantList commands;
    for (const QVariant &item : command.value(QStringLiteral("commands")).toList()) {
        const QString op = item.toMap().value(QStringLiteral("op")).toString();
        if (op != QLatin1String("trait.set") && op != QLatin1String("trait.reset") && op != QLatin1String("extension.enable") && op != QLatin1String("preset.apply")) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("agent.tune takes trait.set, trait.reset, extension.enable and preset.apply."));
        }
        commands.append(item);
    }
    const QString personalityId = personalityIdOf(member);
    Map personalities = document.value(kPersonalities).toMap();
    Map personality = personalities.value(personalityId).toMap();
    const QVariantMap definition{
        {QStringLiteral("name"), name},
        {QStringLiteral("personality"), Map{{QStringLiteral("text"), personality.value(QStringLiteral("text"))}, {QStringLiteral("extensions"), personality.value(QStringLiteral("extensions")).toMap()}}},
    };
    const AgentCommands::Result tuned = AgentCommands::applyAll(definition, commands);
    if (!tuned.ok) {
        return refused(tuned.code, tuned.message);
    }
    personality.insert(QStringLiteral("extensions"), tuned.definition.value(QStringLiteral("personality")).toMap().value(QStringLiteral("extensions")));
    personalities.insert(personalityId, personality);
    Map next = document;
    next.insert(kPersonalities, personalities);
    return done(next, QStringLiteral("%1: %2").arg(name, tuned.summary), {QStringLiteral("@%1.personality").arg(id)});
}

Result agentRemove(const Map &document, const Map &command)
{
    const QString id = text(command, QStringLiteral("id"));
    List members = membersOf(document);
    const int index = memberIndex(members, id);
    if (index < 0) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no agent \"%1\".").arg(id));
    }
    const QString name = memberName(document, id);
    const QString personalityId = personalityIdOf(members.at(index).toMap());
    members.removeAt(index);
    Map next = withMembers(document, members);

    const auto without = [&](const List &connections) {
        List kept;
        for (const QVariant &item : connections) {
            const Map connection = item.toMap();
            if (connection.value(QStringLiteral("from")).toString() != id && connection.value(QStringLiteral("to")).toString() != id) {
                kept.append(connection);
            }
        }
        return kept;
    };
    next = withExecutableConnections(next, without(executableConnections(next)));
    next = withSketchedConnections(next, without(sketchedConnections(next)));

    // Its personality goes with it unless another agent still uses it.
    bool shared = false;
    for (const QVariant &other : std::as_const(members)) {
        shared = shared || personalityIdOf(other.toMap()) == personalityId;
    }
    if (!shared) {
        Map personalities = next.value(kPersonalities).toMap();
        personalities.remove(personalityId);
        next.insert(kPersonalities, personalities);
    }
    Map variants = next.value(kVariants).toMap();
    for (const QString &key : variants.keys()) {
        if (key.startsWith(id + QLatin1Char('.'))) {
            variants.remove(key);
        }
    }
    next.insert(kVariants, variants);
    Map nodes = nodePositions(next);
    nodes.remove(id);
    next = withNodePositions(next, nodes);
    // Its identity goes with it, so an agent added later under the same
    // handle is someone new and never sees this one's conversations.
    Map identities = next.value(kIdentities).toMap();
    identities.remove(id);
    next.insert(kIdentities, identities);

    Map harness = harnessOf(next);
    if (harness.value(QStringLiteral("coordinator")).toString() == id) {
        harness.insert(QStringLiteral("coordinator"), members.isEmpty() ? QString() : members.first().toMap().value(QStringLiteral("id")).toString());
        next = withHarness(next, harness);
    }
    return done(next, QStringLiteral("Removed %1").arg(name), {QStringLiteral("@swarm")});
}

Result agentRename(const Map &document, const Map &command)
{
    const QString id = text(command, QStringLiteral("id"));
    const QString newId = text(command, QStringLiteral("newId")).trimmed();
    if (memberIndex(membersOf(document), id) < 0) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no agent \"%1\".").arg(id));
    }
    if (!handlePattern().match(newId).hasMatch()) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("An agent id is lowercase letters, digits and -, up to 64 characters."));
    }
    if (newId == id) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("That is already its id."));
    }
    if (StudioDocument::memberIds(document).contains(newId)) {
        return refused(QStringLiteral("DUPLICATE"), QStringLiteral("There is already an agent \"%1\".").arg(newId));
    }
    return done(renameEverywhere(document, id, newId), QStringLiteral("Renamed @%1 to @%2").arg(id, newId), {QStringLiteral("@%1").arg(newId)});
}

Result agentSet(const Map &document, const Map &command)
{
    const QString id = text(command, QStringLiteral("id"));
    const QString field = text(command, QStringLiteral("field"));
    const QVariant value = command.value(QStringLiteral("value"));
    List members = membersOf(document);
    const int index = memberIndex(members, id);
    if (index < 0) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no agent \"%1\".").arg(id));
    }
    Map member = members.at(index).toMap();
    const QString name = memberName(document, id);
    const QString bound = member.value(QStringLiteral("agentId")).toString();
    const auto boundRefusal = [&]() {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("%1 is a saved Agent, so its role, personality, instructions and model belong to that Agent: edit them in the inspector, which edits the saved Agent, and save it there. The swarm only sets what it may do here.").arg(name));
    };
    const auto commit = [&](const QString &summary, const QString &part) {
        members[index] = member;
        return done(withMembers(document, members), summary, {part.isEmpty() ? QStringLiteral("@%1").arg(id) : QStringLiteral("@%1.%2").arg(id, part)});
    };

    if (field == QStringLiteral("name")) {
        const QString next = oneLine(value.toString());
        if (next.isEmpty() || next.size() > AgentSchemas::maximumNameLength) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A name is 1 to %1 characters.").arg(AgentSchemas::maximumNameLength));
        }
        if (next == name) {
            return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("That is already its name."));
        }
        member.insert(QStringLiteral("name"), next);
        return commit(QStringLiteral("Renamed %1 to %2").arg(name, next), QString());
    }
    if (StudioDocument::variantFields().contains(field)) {
        if (!bound.isEmpty()) {
            return boundRefusal();
        }
        const bool document_ = field == QStringLiteral("personality") || field == QStringLiteral("instructions");
        QString next = value.toString();
        next = document_ ? next.trimmed() : oneLine(next);
        // The same limits as a saved Agent (agent_schemas.h).
        const int limit = field == QStringLiteral("personality") ? AgentSchemas::maximumPersonalityLength
            : field == QStringLiteral("instructions")            ? AgentSchemas::maximumInstructionsLength
            : field == QStringLiteral("summary")                 ? 500
                                                                 : AgentSchemas::maximumRoleLength;
        if (next.size() > limit) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("That text is longer than %1 characters.").arg(limit));
        }
        if (next == StudioDocument::fieldText(document, id, field)) {
            return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("That is already its %1.").arg(field));
        }
        return done(withFieldText(document, id, field, next), QStringLiteral("Edited %1's %2").arg(name, field), {QStringLiteral("@%1.%2").arg(id, field)});
    }
    if (field == QStringLiteral("provider") || field == QStringLiteral("model") || field == QStringLiteral("maxOutputTokens") || field == QStringLiteral("temperature")) {
        if (!bound.isEmpty()) {
            return boundRefusal();
        }
        Map engine = member.value(QStringLiteral("engine")).toMap();
        if (field == QStringLiteral("provider") || field == QStringLiteral("model")) {
            const QString next = value.toString().trimmed();
            if (next.isEmpty() || next.size() > 200) {
                return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Name a %1.").arg(field));
            }
            engine.insert(field, next);
        } else if (isNull(value)) {
            engine.remove(field);
        } else {
            double number = 0;
            if (!numberValue(value, &number)) {
                return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("%1 is a number.").arg(field));
            }
            if (field == QStringLiteral("maxOutputTokens")) {
                if (number != std::floor(number) || number < 1 || number > 200000) {
                    return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("The longest reply is a whole number of tokens from 1 to 200,000."));
                }
                engine.insert(field, qlonglong(number));
            } else {
                if (number < 0 || number > 2) {
                    return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Temperature goes from 0 to 2."));
                }
                engine.insert(field, number);
            }
        }
        if (engine == member.value(QStringLiteral("engine")).toMap()) {
            return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("That is already its %1.").arg(field));
        }
        member.insert(QStringLiteral("engine"), engine);
        return commit(QStringLiteral("Changed %1's engine").arg(name), QStringLiteral("engine"));
    }
    if (field == QStringLiteral("permissions")) {
        if (!isList(value)) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Permissions are a list."));
        }
        QStringList next;
        for (const QString &permission : stringList(value)) {
            if (!AgentPolicy::permissionIds().contains(permission)) {
                return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("\"%1\" isn't a permission (known: %2).").arg(permission, AgentPolicy::permissionIds().join(QStringLiteral(", "))));
            }
            if (!next.contains(permission)) {
                next.append(permission);
            }
        }
        if (next == stringList(member.value(QStringLiteral("permissions")))) {
            return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("Those are already its permissions."));
        }
        member.insert(QStringLiteral("permissions"), toList(next));
        return commit(QStringLiteral("Changed what %1 may do").arg(name), QStringLiteral("tools"));
    }
    if (field == QStringLiteral("libraries")) {
        if (!isList(value)) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Memory scopes are a list."));
        }
        const QStringList declared = harnessOf(document).value(QStringLiteral("libraries")).toMap().keys();
        QStringList next;
        for (const QString &scope : stringList(value)) {
            if (!declared.contains(scope)) {
                return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("The swarm has no memory scope \"%1\". Add it to the swarm first.").arg(scope));
            }
            if (!next.contains(scope)) {
                next.append(scope);
            }
        }
        if (next == stringList(member.value(QStringLiteral("memory")).toMap().value(QStringLiteral("libraries")))) {
            return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("That is already what it can read."));
        }
        if (next.isEmpty()) {
            member.remove(QStringLiteral("memory"));
        } else {
            member.insert(QStringLiteral("memory"), Map{{QStringLiteral("libraries"), toList(next)}});
            // Reading a Library needs library.read; the two go together.
            QStringList permissions = stringList(member.value(QStringLiteral("permissions")));
            if (!permissions.contains(AgentPolicy::libraryRead)) {
                permissions.append(AgentPolicy::libraryRead);
                member.insert(QStringLiteral("permissions"), toList(permissions));
            }
        }
        return commit(QStringLiteral("Changed what %1 can read").arg(name), QStringLiteral("memory"));
    }
    if (field == QStringLiteral("budgetMicros")) {
        if (isNull(value)) {
            member.remove(field);
        } else {
            double number = 0;
            if (!numberValue(value, &number) || number < 0 || number != std::floor(number) || number > 1e12) {
                return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A spending cap is a whole amount of micro-dollars, 0 or more."));
            }
            member.insert(field, qlonglong(number));
        }
        if (member == members.at(index).toMap()) {
            return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("That is already its spending cap."));
        }
        return commit(QStringLiteral("Changed %1's spending cap").arg(name), QStringLiteral("tools"));
    }
    if (field == QStringLiteral("maxAttempts")) {
        double number = 0;
        if (!numberValue(value, &number) || number != std::floor(number) || number < 1 || number > AgentPolicy::maximumAttempts) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Attempts go from 1 to %1.").arg(AgentPolicy::maximumAttempts));
        }
        if (member.value(field, 1).toInt() == int(number)) {
            return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("That is already its number of attempts."));
        }
        member.insert(field, int(number));
        return commit(QStringLiteral("Changed %1's attempts").arg(name), QStringLiteral("tools"));
    }
    if (field == QStringLiteral("coordinator")) {
        Map harness = harnessOf(document);
        if (harness.value(QStringLiteral("coordinator")).toString() == id) {
            return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("%1 already receives the objective.").arg(name));
        }
        harness.insert(QStringLiteral("coordinator"), id);
        return done(withHarness(document, harness), QStringLiteral("Made %1 the coordinator").arg(name), {QStringLiteral("@%1").arg(id), QStringLiteral("@swarm")});
    }
    return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("An agent has no field \"%1\".").arg(field));
}

Result connectionAdd(const Map &document, const Map &command)
{
    const QString from = text(command, QStringLiteral("from"));
    const QString to = text(command, QStringLiteral("to"));
    const QString kind = text(command, QStringLiteral("kind")).isEmpty() ? HarnessSpec::delegates : text(command, QStringLiteral("kind"));
    const QStringList ids = StudioDocument::memberIds(document);
    for (const QString &end : {from, to}) {
        if (!ids.contains(end)) {
            return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no agent \"%1\".").arg(end));
        }
    }
    if (from == to) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("An agent can't have a relationship with itself."));
    }
    if (!isExecutableKind(kind) && kind != HarnessSpec::informs) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A relationship is delegates, reviews or informs."));
    }
    if (connectionExists(document, from, to, kind)) {
        return refused(QStringLiteral("DUPLICATE"), QStringLiteral("%1 already %2 %3.").arg(memberName(document, from), kind, memberName(document, to)));
    }
    Map connection{{QStringLiteral("from"), from}, {QStringLiteral("to"), to}, {QStringLiteral("kind"), kind}};
    for (const QString &key : {QStringLiteral("capabilities"), QStringLiteral("share"), QStringLiteral("maxRounds"), QStringLiteral("note")}) {
        const QVariant value = command.value(key);
        const bool empty = isNull(value) || (isList(value) && value.toList().isEmpty())
            || (value.typeId() == QMetaType::QString && value.toString().trimmed().isEmpty());
        if (!empty) {
            connection.insert(key, value);
        }
    }
    Map next = appendConnection(document, connection);
    QString summary = QStringLiteral("Connected: %1").arg(relationshipWords(document, connection));
    if (kind == HarnessSpec::delegates) {
        // Delegating is a permission; drawing the relationship grants it.
        List members = membersOf(next);
        if (grant(members, from, AgentPolicy::tasksDelegate)) {
            next = withMembers(next, members);
            summary.append(QStringLiteral(" (and allowed %1 to delegate)").arg(memberName(document, from)));
        }
    }
    return done(next, summary, {QStringLiteral("@%1").arg(connectionId(connection))});
}

Result connectionSet(const Map &document, const Map &command)
{
    const FoundConnection found = findConnection(document, text(command, QStringLiteral("connection")));
    if (!found.found) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no such relationship."));
    }
    const QString field = text(command, QStringLiteral("field"));
    const QVariant value = command.value(QStringLiteral("value"));
    Map connection = found.connection;
    const QString kind = connection.value(QStringLiteral("kind")).toString();

    if (field == QStringLiteral("kind")) {
        const QString nextKind = value.toString();
        if (!isExecutableKind(nextKind) && nextKind != HarnessSpec::informs) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A relationship is delegates, reviews or informs."));
        }
        if (nextKind == kind) {
            return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("It is already %1.").arg(kind));
        }
        const QString from = connection.value(QStringLiteral("from")).toString();
        const QString to = connection.value(QStringLiteral("to")).toString();
        if (connectionExists(document, from, to, nextKind)) {
            return refused(QStringLiteral("DUPLICATE"), QStringLiteral("%1 already %2 %3.").arg(memberName(document, from), nextKind, memberName(document, to)));
        }
        connection.insert(QStringLiteral("kind"), nextKind);
        Map next = appendConnection(removeConnectionAt(document, found), connection);
        if (nextKind == HarnessSpec::delegates) {
            List members = membersOf(next);
            if (grant(members, from, AgentPolicy::tasksDelegate)) {
                next = withMembers(next, members);
            }
        }
        return done(next, QStringLiteral("Changed to: %1").arg(relationshipWords(document, connection)), {QStringLiteral("@%1").arg(connectionId(connection))});
    }
    if (field == QStringLiteral("note")) {
        if (!found.sketched) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Only sketched relationships carry a note."));
        }
        connection.insert(field, value.toString().left(500));
    } else if (found.sketched) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A dashed \"informs\" line is only a note for now, so it has no settings."));
    } else if (field == QStringLiteral("capabilities")) {
        if (!isList(value)) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Capabilities are a list."));
        }
        QStringList capabilities;
        for (const QString &capability : stringList(value)) {
            const QString trimmed = capability.trimmed();
            if (!trimmed.isEmpty() && trimmed.size() <= 200 && !capabilities.contains(trimmed)) {
                capabilities.append(trimmed);
            }
        }
        if (capabilities.isEmpty()) {
            connection.remove(field);
        } else {
            connection.insert(field, toList(capabilities));
        }
    } else if (field == QStringLiteral("share")) {
        const QString share = value.toString();
        if (share != QStringLiteral("result") && share != QStringLiteral("result_and_evidence")) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("What flows back is result or result_and_evidence."));
        }
        connection.insert(field, share);
    } else if (field == QStringLiteral("maxRounds") || field == QStringLiteral("budgetMicros")) {
        if (kind != HarnessSpec::reviews) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Rounds and a review budget apply to reviews relationships."));
        }
        if (isNull(value)) {
            connection.remove(field);
        } else {
            double number = 0;
            const double maximum = field == QStringLiteral("maxRounds") ? 3 : 1e12;
            const double minimum = field == QStringLiteral("maxRounds") ? 1 : 0;
            if (!numberValue(value, &number) || number != std::floor(number) || number < minimum || number > maximum) {
                return refused(QStringLiteral("INVALID_COMMAND"), field == QStringLiteral("maxRounds")
                    ? QStringLiteral("A review allows 1 to 3 rounds of changes.")
                    : QStringLiteral("A review budget is a whole amount of micro-dollars, 0 or more."));
            }
            connection.insert(field, qlonglong(number));
        }
    } else {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A relationship has no field \"%1\".").arg(field));
    }
    if (connection == found.connection) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("Nothing changed."));
    }
    List connections = found.sketched ? sketchedConnections(document) : executableConnections(document);
    connections[found.index] = connection;
    const Map next = found.sketched ? withSketchedConnections(document, connections) : withExecutableConnections(document, connections);
    return done(next, QStringLiteral("Edited: %1").arg(relationshipWords(document, connection)), {QStringLiteral("@%1").arg(connectionId(connection))});
}

Result connectionReverse(const Map &document, const Map &command)
{
    const FoundConnection found = findConnection(document, text(command, QStringLiteral("connection")));
    if (!found.found) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no such relationship."));
    }
    Map connection = found.connection;
    const QString from = connection.value(QStringLiteral("to")).toString();
    const QString to = connection.value(QStringLiteral("from")).toString();
    const QString kind = connection.value(QStringLiteral("kind")).toString();
    if (connectionExists(document, from, to, kind)) {
        return refused(QStringLiteral("DUPLICATE"), QStringLiteral("%1 already %2 %3.").arg(memberName(document, from), kind, memberName(document, to)));
    }
    connection.insert(QStringLiteral("from"), from);
    connection.insert(QStringLiteral("to"), to);
    List connections = found.sketched ? sketchedConnections(document) : executableConnections(document);
    connections[found.index] = connection;
    Map next = found.sketched ? withSketchedConnections(document, connections) : withExecutableConnections(document, connections);
    if (kind == HarnessSpec::delegates) {
        List members = membersOf(next);
        if (grant(members, from, AgentPolicy::tasksDelegate)) {
            next = withMembers(next, members);
        }
    }
    return done(next, QStringLiteral("Reversed: %1").arg(relationshipWords(document, connection)), {QStringLiteral("@%1").arg(connectionId(connection))});
}

Result connectionRemove(const Map &document, const Map &command)
{
    const FoundConnection found = findConnection(document, text(command, QStringLiteral("connection")));
    if (!found.found) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no such relationship."));
    }
    return done(removeConnectionAt(document, found), QStringLiteral("Disconnected: %1").arg(relationshipWords(document, found.connection)), {QStringLiteral("@swarm")});
}

Result harnessSet(const Map &document, const Map &command)
{
    const QString field = text(command, QStringLiteral("field"));
    const QVariant value = command.value(QStringLiteral("value"));
    Map harness = harnessOf(document);
    Map objective = harness.value(QStringLiteral("objective")).toMap();
    Map limits = harness.value(QStringLiteral("limits")).toMap();
    QString summary;

    if (field == QStringLiteral("id")) {
        const QString id = value.toString().trimmed();
        if (!handlePattern().match(id).hasMatch()) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("An id is lowercase letters, digits and -, up to 64 characters."));
        }
        harness.insert(field, id);
        summary = QStringLiteral("Changed the swarm's id");
    } else if (field == QStringLiteral("title") || field == QStringLiteral("description")) {
        const QString next = field == QStringLiteral("title") ? oneLine(value.toString()) : value.toString().trimmed();
        if (next.size() > (field == QStringLiteral("title") ? 200 : 2000)) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("That text is too long."));
        }
        if (next.isEmpty()) {
            harness.remove(field);
        } else {
            harness.insert(field, next);
        }
        summary = QStringLiteral("Changed the swarm's %1").arg(field);
    } else if (field == QStringLiteral("objective") || field == QStringLiteral("objectiveTitle")) {
        const QString next = value.toString().trimmed();
        if (next.isEmpty()) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("An objective needs words."));
        }
        objective.insert(field == QStringLiteral("objective") ? QStringLiteral("objective") : QStringLiteral("title"), next);
        harness.insert(QStringLiteral("objective"), objective);
        summary = QStringLiteral("Changed the objective");
    } else if (field == QStringLiteral("acceptanceCriteria")) {
        QStringList criteria;
        for (const QString &criterion : stringList(value)) {
            if (!criterion.trimmed().isEmpty()) {
                criteria.append(criterion.trimmed());
            }
        }
        if (criteria.isEmpty()) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("An objective needs at least one way to tell it is done."));
        }
        objective.insert(field, toList(criteria));
        harness.insert(QStringLiteral("objective"), objective);
        summary = QStringLiteral("Changed how the objective is checked");
    } else if (field == QStringLiteral("budgetMicros") || field == QStringLiteral("maxTasks")) {
        if (isNull(value)) {
            limits.remove(field);
        } else {
            double number = 0;
            if (!numberValue(value, &number) || number != std::floor(number) || number < (field == QStringLiteral("maxTasks") ? 1 : 0)) {
                return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("That limit is a whole number."));
            }
            limits.insert(field, qlonglong(number));
        }
        harness.insert(QStringLiteral("limits"), limits);
        summary = field == QStringLiteral("budgetMicros") ? QStringLiteral("Changed the run's spending cap") : QStringLiteral("Changed the run's task limit");
    } else {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("The swarm has no field \"%1\".").arg(field));
    }
    if (harness == harnessOf(document)) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("Nothing changed."));
    }
    return done(withHarness(document, harness), summary, {QStringLiteral("@swarm")});
}

Result libraryAdd(const Map &document, const Map &command)
{
    const QString scope = text(command, QStringLiteral("scope")).trimmed();
    if (!handlePattern().match(scope).hasMatch()) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A memory scope's name is lowercase letters, digits and -."));
    }
    Map harness = harnessOf(document);
    Map libraries = harness.value(QStringLiteral("libraries")).toMap();
    if (libraries.contains(scope)) {
        return refused(QStringLiteral("DUPLICATE"), QStringLiteral("The swarm already has a memory scope \"%1\".").arg(scope));
    }
    const QString description = text(command, QStringLiteral("description")).trimmed().left(500);
    libraries.insert(scope, description.isEmpty() ? Map{} : Map{{QStringLiteral("description"), description}});
    harness.insert(QStringLiteral("libraries"), libraries);
    return done(withHarness(document, harness), QStringLiteral("Added the memory scope %1").arg(scope), {QStringLiteral("@swarm")});
}

Result libraryRemove(const Map &document, const Map &command)
{
    const QString scope = text(command, QStringLiteral("scope"));
    Map harness = harnessOf(document);
    Map libraries = harness.value(QStringLiteral("libraries")).toMap();
    if (!libraries.contains(scope)) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("The swarm has no memory scope \"%1\".").arg(scope));
    }
    libraries.remove(scope);
    harness.insert(QStringLiteral("libraries"), libraries);
    List members = harness.value(kMembers).toList();
    for (QVariant &item : members) {
        Map member = item.toMap();
        QStringList scopes = stringList(member.value(QStringLiteral("memory")).toMap().value(QStringLiteral("libraries")));
        if (scopes.removeAll(scope) > 0) {
            if (scopes.isEmpty()) {
                member.remove(QStringLiteral("memory"));
            } else {
                member.insert(QStringLiteral("memory"), Map{{QStringLiteral("libraries"), toList(scopes)}});
            }
            item = member;
        }
    }
    harness.insert(kMembers, members);
    Map next = withHarness(document, harness);
    Map fixtures = next.value(kFixtures).toMap();
    fixtures.remove(scope);
    next.insert(kFixtures, fixtures);
    return done(next, QStringLiteral("Removed the memory scope %1").arg(scope), {QStringLiteral("@swarm")});
}

QString fixtureName(const QString &name)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9 ._-]{0,95}$"));
    return pattern.match(name).hasMatch() && !name.contains(QStringLiteral("..")) ? name : QString();
}

Result fixtureSet(const Map &document, const Map &command)
{
    const QString scope = text(command, QStringLiteral("scope"));
    if (!harnessOf(document).value(QStringLiteral("libraries")).toMap().contains(scope)) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("The swarm has no memory scope \"%1\".").arg(scope));
    }
    const QString name = fixtureName(text(command, QStringLiteral("name")).trimmed());
    if (name.isEmpty()) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A test file needs a plain file name, such as notes.md."));
    }
    const QString body = text(command, QStringLiteral("text"));
    if (body.toUtf8().size() > kFixtureBytes) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A test file can hold at most 200 KB."));
    }
    Map fixtures = document.value(kFixtures).toMap();
    List files = fixtures.value(scope).toList();
    bool replaced = false;
    for (QVariant &item : files) {
        if (item.toMap().value(QStringLiteral("name")).toString() == name) {
            item = Map{{QStringLiteral("name"), name}, {QStringLiteral("text"), body}};
            replaced = true;
        }
    }
    if (!replaced) {
        if (files.size() >= kFixtureFiles) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A memory scope can hold at most %1 test files.").arg(kFixtureFiles));
        }
        files.append(Map{{QStringLiteral("name"), name}, {QStringLiteral("text"), body}});
    }
    fixtures.insert(scope, files);
    Map next = document;
    next.insert(kFixtures, fixtures);
    return done(next, QStringLiteral("Set the test file %1 in %2").arg(name, scope), {QStringLiteral("@swarm")});
}

Result fixtureRemove(const Map &document, const Map &command)
{
    const QString scope = text(command, QStringLiteral("scope"));
    const QString name = text(command, QStringLiteral("name"));
    Map fixtures = document.value(kFixtures).toMap();
    List files = fixtures.value(scope).toList();
    const qsizetype before = files.size();
    files.removeIf([&](const QVariant &item) { return item.toMap().value(QStringLiteral("name")).toString() == name; });
    if (files.size() == before) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("%1 has no test file \"%2\".").arg(scope, name));
    }
    if (files.isEmpty()) {
        fixtures.remove(scope);
    } else {
        fixtures.insert(scope, files);
    }
    Map next = document;
    next.insert(kFixtures, fixtures);
    return done(next, QStringLiteral("Removed the test file %1 from %2").arg(name, scope), {QStringLiteral("@swarm")});
}

struct VariantTarget
{
    bool ok = false;
    QString message;
    QString member;
    QString field;
};

VariantTarget variantTarget(const Map &document, const QString &reference)
{
    const auto target = StudioDocument::parseTarget(reference);
    if (!target || target->kind != QStringLiteral("field") || !StudioDocument::variantFields().contains(target->field)) {
        return {false, QStringLiteral("Variants belong to an agent's personality, role or summary, such as @reviewer.personality."), {}, {}};
    }
    const Map member = StudioDocument::member(document, target->member);
    if (member.isEmpty()) {
        return {false, QStringLiteral("There is no agent \"%1\".").arg(target->member), {}, {}};
    }
    if (!member.value(QStringLiteral("agentId")).toString().isEmpty()) {
        return {false, QStringLiteral("%1 is an existing Agent; its text is set in that Agent.").arg(memberName(document, target->member)), {}, {}};
    }
    return {true, {}, target->member, target->field};
}

List variantItems(const Map &document, const QString &member, const QString &field)
{
    return document.value(kVariants).toMap().value(variantKey(member, field)).toList();
}

Map withVariantItems(Map document, const QString &member, const QString &field, const List &items)
{
    Map variants = document.value(kVariants).toMap();
    if (items.isEmpty()) {
        variants.remove(variantKey(member, field));
    } else {
        variants.insert(variantKey(member, field), items);
    }
    document.insert(kVariants, variants);
    return document;
}

int variantIndex(const List &items, const QString &name)
{
    for (int index = 0; index < items.size(); ++index) {
        if (items.at(index).toMap().value(QStringLiteral("name")).toString().compare(name, Qt::CaseInsensitive) == 0) {
            return index;
        }
    }
    return -1;
}

Result variantSave(const Map &document, const Map &command)
{
    const VariantTarget target = variantTarget(document, text(command, QStringLiteral("target")));
    if (!target.ok) {
        return refused(QStringLiteral("INVALID_COMMAND"), target.message);
    }
    const QString name = oneLine(text(command, QStringLiteral("name")));
    if (name.isEmpty() || name.size() > 60) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Give the variant a name of up to 60 characters."));
    }
    const bool given = command.contains(QStringLiteral("value")) && !isNull(command.value(QStringLiteral("value")));
    QString value = given ? command.value(QStringLiteral("value")).toString() : StudioDocument::fieldText(document, target.member, target.field);
    if (target.field != QStringLiteral("personality")) {
        value = oneLine(value);
    }
    if (target.field == QStringLiteral("personality") && value.trimmed().isEmpty()) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A personality variant can't be empty."));
    }
    List items = variantItems(document, target.member, target.field);
    const int index = variantIndex(items, name);
    const Map item{{QStringLiteral("name"), name}, {QStringLiteral("value"), value}};
    if (index >= 0) {
        if (items.at(index).toMap().value(QStringLiteral("value")).toString() == value) {
            return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("\"%1\" already holds that text.").arg(name));
        }
        items[index] = item;
    } else {
        if (items.size() >= 12) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A field keeps 12 variants at most. Remove one first."));
        }
        items.append(item);
    }
    return done(withVariantItems(document, target.member, target.field, items),
                QStringLiteral("%1 the variant \"%2\" of %3's %4").arg(index >= 0 ? QStringLiteral("Updated") : QStringLiteral("Saved"), name, memberName(document, target.member), target.field),
                {QStringLiteral("@%1.%2").arg(target.member, target.field)});
}

Result variantUse(const Map &document, const Map &command)
{
    const VariantTarget target = variantTarget(document, text(command, QStringLiteral("target")));
    if (!target.ok) {
        return refused(QStringLiteral("INVALID_COMMAND"), target.message);
    }
    List items = variantItems(document, target.member, target.field);
    const int index = variantIndex(items, text(command, QStringLiteral("name")));
    if (index < 0) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no variant \"%1\".").arg(text(command, QStringLiteral("name"))));
    }
    const QString value = items.at(index).toMap().value(QStringLiteral("value")).toString();
    const QString current = StudioDocument::fieldText(document, target.member, target.field);
    if (value == current) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("\"%1\" is already in use.").arg(items.at(index).toMap().value(QStringLiteral("name")).toString()));
    }
    // Text no variant holds is kept, so switching never loses work.
    bool held = current.trimmed().isEmpty();
    for (const QVariant &item : std::as_const(items)) {
        held = held || item.toMap().value(QStringLiteral("value")).toString() == current;
    }
    Map next = document;
    if (!held) {
        QString keep = QStringLiteral("Before \"%1\"").arg(items.at(index).toMap().value(QStringLiteral("name")).toString()).left(60);
        for (int suffix = 2; variantIndex(items, keep) >= 0; ++suffix) {
            keep = QStringLiteral("Before \"%1\" %2").arg(items.at(index).toMap().value(QStringLiteral("name")).toString().left(40)).arg(suffix);
        }
        if (items.size() < 12) {
            items.append(Map{{QStringLiteral("name"), keep}, {QStringLiteral("value"), current}});
            next = withVariantItems(next, target.member, target.field, items);
        }
    }
    next = withFieldText(next, target.member, target.field, value);
    return done(next, QStringLiteral("Switched %1's %2 to \"%3\"").arg(memberName(document, target.member), target.field, items.at(index).toMap().value(QStringLiteral("name")).toString()),
                {QStringLiteral("@%1.%2").arg(target.member, target.field)});
}

Result variantRename(const Map &document, const Map &command)
{
    const VariantTarget target = variantTarget(document, text(command, QStringLiteral("target")));
    if (!target.ok) {
        return refused(QStringLiteral("INVALID_COMMAND"), target.message);
    }
    List items = variantItems(document, target.member, target.field);
    const int index = variantIndex(items, text(command, QStringLiteral("name")));
    const QString newName = oneLine(text(command, QStringLiteral("newName")));
    if (index < 0) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no variant \"%1\".").arg(text(command, QStringLiteral("name"))));
    }
    if (newName.isEmpty() || newName.size() > 60) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Give the variant a name of up to 60 characters."));
    }
    const int clash = variantIndex(items, newName);
    if (clash >= 0 && clash != index) {
        return refused(QStringLiteral("DUPLICATE"), QStringLiteral("There is already a variant \"%1\".").arg(newName));
    }
    Map item = items.at(index).toMap();
    if (item.value(QStringLiteral("name")).toString() == newName) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("That is already its name."));
    }
    item.insert(QStringLiteral("name"), newName);
    items[index] = item;
    return done(withVariantItems(document, target.member, target.field, items), QStringLiteral("Renamed a variant to \"%1\"").arg(newName),
                {QStringLiteral("@%1.%2").arg(target.member, target.field)});
}

Result variantRemove(const Map &document, const Map &command)
{
    const VariantTarget target = variantTarget(document, text(command, QStringLiteral("target")));
    if (!target.ok) {
        return refused(QStringLiteral("INVALID_COMMAND"), target.message);
    }
    List items = variantItems(document, target.member, target.field);
    const int index = variantIndex(items, text(command, QStringLiteral("name")));
    if (index < 0) {
        return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no variant \"%1\".").arg(text(command, QStringLiteral("name"))));
    }
    const QString name = items.at(index).toMap().value(QStringLiteral("name")).toString();
    items.removeAt(index);
    return done(withVariantItems(document, target.member, target.field, items), QStringLiteral("Removed the variant \"%1\"").arg(name),
                {QStringLiteral("@%1.%2").arg(target.member, target.field)});
}

Result layoutMove(const Map &document, const Map &command)
{
    const Map positions = command.value(QStringLiteral("positions")).toMap();
    const QStringList ids = StudioDocument::memberIds(document);
    Map nodes = nodePositions(document);
    int moved = 0;
    for (auto position = positions.constBegin(); position != positions.constEnd(); ++position) {
        if (!ids.contains(position.key())) {
            return refused(QStringLiteral("NOT_FOUND"), QStringLiteral("There is no agent \"%1\".").arg(position.key()));
        }
        double x = 0;
        double y = 0;
        const Map at = position.value().toMap();
        if (!numberValue(at.value(QStringLiteral("x")), &x) || !numberValue(at.value(QStringLiteral("y")), &y)
            || std::fabs(x) > 100000 || std::fabs(y) > 100000) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A position is {x, y} in world units."));
        }
        const Map next{{QStringLiteral("x"), x}, {QStringLiteral("y"), y}};
        if (nodes.value(position.key()).toMap() != next) {
            nodes.insert(position.key(), next);
            ++moved;
        }
    }
    if (moved == 0) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("Nothing moved."));
    }
    Result result = done(withNodePositions(document, nodes), moved == 1 ? QStringLiteral("Moved %1").arg(memberName(document, positions.firstKey())) : QStringLiteral("Moved %1 agents").arg(moved));
    result.presentationOnly = true;
    return result;
}

Result layoutRecenter(const Map &document)
{
    const QStringList ids = StudioDocument::memberIds(document);
    Map nodes = nodePositions(document);
    if (ids.isEmpty()) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("There is nothing to centre yet."));
    }
    double left = 1e18, right = -1e18, top = 1e18, bottom = -1e18;
    for (const QString &id : ids) {
        const Map at = nodes.value(id).toMap();
        left = std::min(left, at.value(QStringLiteral("x")).toDouble());
        right = std::max(right, at.value(QStringLiteral("x")).toDouble());
        top = std::min(top, at.value(QStringLiteral("y")).toDouble());
        bottom = std::max(bottom, at.value(QStringLiteral("y")).toDouble());
    }
    const double dx = snapped((left + right) / 2);
    const double dy = snapped((top + bottom) / 2);
    if (dx == 0 && dy == 0) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("The graph is already centred on the origin."));
    }
    for (const QString &id : ids) {
        const Map at = nodes.value(id).toMap();
        nodes.insert(id, Map{{QStringLiteral("x"), at.value(QStringLiteral("x")).toDouble() - dx}, {QStringLiteral("y"), at.value(QStringLiteral("y")).toDouble() - dy}});
    }
    Result result = done(withNodePositions(document, nodes), QStringLiteral("Centred the graph on the origin"));
    result.presentationOnly = true;
    return result;
}

Result layoutArrange(const Map &document)
{
    const QHash<QString, QPointF> positions = arranged(document);
    if (positions.isEmpty()) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("There is nothing to arrange yet."));
    }
    Map nodes;
    for (auto position = positions.constBegin(); position != positions.constEnd(); ++position) {
        nodes.insert(position.key(), Map{{QStringLiteral("x"), position->x()}, {QStringLiteral("y"), position->y()}});
    }
    if (nodes == nodePositions(document)) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("The graph is already arranged."));
    }
    Result result = done(withNodePositions(document, nodes), QStringLiteral("Arranged the graph"));
    result.presentationOnly = true;
    return result;
}

Result layoutView(const Map &document, const Map &command)
{
    Map presentation = document.value(kPresentation).toMap();
    if (command.contains(QStringLiteral("camera"))) {
        const Map camera = command.value(QStringLiteral("camera")).toMap();
        double x = 0, y = 0, zoom = 1;
        if (!numberValue(camera.value(QStringLiteral("x")), &x) || !numberValue(camera.value(QStringLiteral("y")), &y)
            || !numberValue(camera.value(QStringLiteral("zoom")), &zoom) || zoom <= 0) {
            return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("A camera is {x, y, zoom}."));
        }
        presentation.insert(QStringLiteral("camera"), Map{{QStringLiteral("x"), x}, {QStringLiteral("y"), y}, {QStringLiteral("zoom"), zoom}});
    }
    if (command.contains(QStringLiteral("snap"))) {
        presentation.insert(QStringLiteral("snap"), command.value(QStringLiteral("snap")).toBool());
    }
    if (presentation == document.value(kPresentation).toMap()) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("Nothing changed."));
    }
    Map next = document;
    next.insert(kPresentation, presentation);
    Result result = done(next, QStringLiteral("Changed the view"));
    result.presentationOnly = true;
    return result;
}

// The envelope's shape: which keys exist and what kind of value each is.
// A definition never carries a credential: a provider's key lives in the
// app's settings, and a definition is something people export and share.
// Anything that names one (a key called apiKey, token, secret, ...) or looks
// like one (sk-..., a bearer token) is refused wherever it appears, in YAML
// and in every command, so it can't be stored by accident or on request.
std::optional<QString> credentialProblem(const QVariant &value, const QString &path = {})
{
    static const QSet<QString> names{
        QStringLiteral("apikey"), QStringLiteral("key"), QStringLiteral("token"), QStringLiteral("accesstoken"), QStringLiteral("authtoken"),
        QStringLiteral("secret"), QStringLiteral("clientsecret"), QStringLiteral("secretkey"), QStringLiteral("accesskey"), QStringLiteral("privatekey"),
        QStringLiteral("password"), QStringLiteral("passwd"), QStringLiteral("authorization"), QStringLiteral("bearer"),
        QStringLiteral("credential"), QStringLiteral("credentials"), QStringLiteral("openaiapikey"), QStringLiteral("anthropicapikey"),
    };
    static const QRegularExpression looksLikeOne(
        QStringLiteral("\\b(?:sk|pk|rk)-[A-Za-z0-9_-]{20,}|\\bBearer\\s+[A-Za-z0-9._~+/-]{20,}|\\bgh[pousr]_[A-Za-z0-9]{30,}|\\bAKIA[0-9A-Z]{16}\\b|-----BEGIN [A-Z ]*PRIVATE KEY-----"));
    static const QString advice = QStringLiteral("Keys and credentials are never part of a definition. Set the provider's key in Settings; the definition only names the provider and the model.");
    if (isMap(value)) {
        const Map map = value.toMap();
        for (auto entry = map.constBegin(); entry != map.constEnd(); ++entry) {
            QString name = entry.key().toLower();
            name.remove(QRegularExpression(QStringLiteral("[^a-z0-9]")));
            const QString here = path.isEmpty() ? entry.key() : path + QLatin1Char('.') + entry.key();
            // Agents and variants are keyed by names people choose; only
            // the fields inside them are checked by name.
            const bool chosen = path.endsWith(kPersonalities) || path.endsWith(kVariants) || path.endsWith(QStringLiteral("libraries")) || path.endsWith(QStringLiteral("positions"));
            if (!chosen && names.contains(name)) {
                return QStringLiteral("\"%1\" looks like a credential. %2").arg(here, advice);
            }
            if (const auto inner = credentialProblem(entry.value(), here)) {
                return inner;
            }
        }
        return std::nullopt;
    }
    if (isList(value)) {
        int index = 0;
        for (const QVariant &item : value.toList()) {
            if (const auto inner = credentialProblem(item, QStringLiteral("%1[%2]").arg(path).arg(index++))) {
                return inner;
            }
        }
        return std::nullopt;
    }
    if (value.typeId() == QMetaType::QString && looksLikeOne.match(value.toString()).hasMatch()) {
        return QStringLiteral("%1 contains what looks like a key or token. %2").arg(path.isEmpty() ? QStringLiteral("The text") : path, advice);
    }
    return std::nullopt;
}

std::optional<QString> shapeProblem(const Map &document)
{
    if (const auto credential = credentialProblem(document)) {
        return credential;
    }
    static const QStringList known{QStringLiteral("contract"), QStringLiteral("version"), kHarness, kPersonalities, kSketch, kVariants, kIdentities, kFixtures, kPresentation};
    for (auto key = document.constBegin(); key != document.constEnd(); ++key) {
        if (!known.contains(key.key())) {
            return QStringLiteral("\"%1\" isn't part of a Studio document (known: %2).").arg(key.key(), known.join(QStringLiteral(", ")));
        }
    }
    if (document.contains(QStringLiteral("contract")) && document.value(QStringLiteral("contract")).toString() != StudioDocument::contractName) {
        return QStringLiteral("contract must be \"%1\".").arg(StudioDocument::contractName);
    }
    if (document.contains(QStringLiteral("version")) && document.value(QStringLiteral("version")).toInt() > StudioDocument::contractVersion) {
        return QStringLiteral("This build reads Studio documents up to version %1.").arg(StudioDocument::contractVersion);
    }
    if (!isMap(document.value(kHarness))) {
        return QStringLiteral("harness must be a block of keys (id, members, connections, ...).");
    }
    const QVariant members = document.value(kHarness).toMap().value(kMembers);
    if (!isNull(members) && !isList(members)) {
        return QStringLiteral("harness.members must be a list.");
    }
    for (const QVariant &item : members.toList()) {
        if (!isMap(item)) {
            return QStringLiteral("Each entry of harness.members must be a block of keys.");
        }
        if (item.toMap().value(QStringLiteral("name")).toString().size() > AgentSchemas::maximumNameLength) {
            return QStringLiteral("harness.members.%1.name is longer than %2 characters.")
                .arg(item.toMap().value(QStringLiteral("id")).toString())
                .arg(AgentSchemas::maximumNameLength);
        }
    }
    const QVariant connections = document.value(kHarness).toMap().value(kConnections);
    if (!isNull(connections) && !isList(connections)) {
        return QStringLiteral("harness.connections must be a list.");
    }
    for (const QVariant &item : connections.toList()) {
        if (!isMap(item)) {
            return QStringLiteral("Each entry of harness.connections must be a block of keys.");
        }
    }
    if (document.contains(kPersonalities)) {
        if (!isMap(document.value(kPersonalities)) && !isNull(document.value(kPersonalities))) {
            return QStringLiteral("personalities must be a block of personalities by id.");
        }
        static const QStringList fields{QStringLiteral("version"), QStringLiteral("title"), QStringLiteral("role"), QStringLiteral("summary"), QStringLiteral("text"), QStringLiteral("instructions"), QStringLiteral("extensions")};
        const Map personalities = document.value(kPersonalities).toMap();
        for (auto entry = personalities.constBegin(); entry != personalities.constEnd(); ++entry) {
            if (!handlePattern().match(entry.key()).hasMatch()) {
                return QStringLiteral("personalities.%1: an id is lowercase letters, digits and -.").arg(entry.key());
            }
            if (!isMap(entry.value())) {
                return QStringLiteral("personalities.%1 must be a block with version, role, summary and text.").arg(entry.key());
            }
            const Map personality = entry.value().toMap();
            for (auto field = personality.constBegin(); field != personality.constEnd(); ++field) {
                if (!fields.contains(field.key())) {
                    return QStringLiteral("personalities.%1.%2 isn't known (known: %3). Permissions, budgets and tools belong to the harness member.").arg(entry.key(), field.key(), fields.join(QStringLiteral(", ")));
                }
                if (field.key() == QStringLiteral("extensions")) {
                    QString reason;
                    if (!PersonalityExtensions::normalize(field.value(), &reason)) {
                        return QStringLiteral("personalities.%1.extensions: %2").arg(entry.key(), reason);
                    }
                    continue;
                }
                if (field.key() != QStringLiteral("version") && !isNull(field.value()) && field.value().typeId() != QMetaType::QString) {
                    return QStringLiteral("personalities.%1.%2 must be text.").arg(entry.key(), field.key());
                }
                // The same limits as a saved Agent (agent_schemas.h), so
                // what the YAML holds can always be saved as one.
                const int limit = field.key() == QStringLiteral("text") ? AgentSchemas::maximumPersonalityLength
                    : field.key() == QStringLiteral("instructions")     ? AgentSchemas::maximumInstructionsLength
                    : field.key() == QStringLiteral("role")             ? AgentSchemas::maximumRoleLength
                    : field.key() == QStringLiteral("summary")          ? 500
                                                                        : 200;
                if (field.key() != QStringLiteral("version") && field.value().toString().size() > limit) {
                    return QStringLiteral("personalities.%1.%2 is longer than %3 characters.").arg(entry.key(), field.key()).arg(limit);
                }
            }
        }
    }
    if (document.contains(kSketch) && !isNull(document.value(kSketch))) {
        if (!isMap(document.value(kSketch))) {
            return QStringLiteral("sketch must be a block holding connections.");
        }
        for (const QVariant &item : document.value(kSketch).toMap().value(kConnections).toList()) {
            if (!isMap(item)) {
                return QStringLiteral("Each entry of sketch.connections must be a block with from, to and kind.");
            }
        }
    }
    if (document.contains(kVariants) && !isNull(document.value(kVariants))) {
        if (!isMap(document.value(kVariants))) {
            return QStringLiteral("variants must be a block of lists by \"agent.field\".");
        }
        const Map variants = document.value(kVariants).toMap();
        for (auto entry = variants.constBegin(); entry != variants.constEnd(); ++entry) {
            if (!isList(entry.value())) {
                return QStringLiteral("variants.%1 must be a list of {name, value}.").arg(entry.key());
            }
            for (const QVariant &item : entry.value().toList()) {
                if (!isMap(item) || item.toMap().value(QStringLiteral("name")).toString().isEmpty() || item.toMap().value(QStringLiteral("value")).typeId() != QMetaType::QString) {
                    return QStringLiteral("variants.%1: each variant needs a name and a value.").arg(entry.key());
                }
            }
        }
    }
    if (document.contains(kPresentation) && !isNull(document.value(kPresentation)) && !isMap(document.value(kPresentation))) {
        return QStringLiteral("presentation must be a block.");
    }
    // A swarm holds each saved Agent once: two members bound to one Agent
    // would share its identity and its conversations.
    {
        QHash<QString, QString> boundBy;
        for (const QVariant &item : membersOf(document)) {
            const Map member = item.toMap();
            const QString agentId = member.value(QStringLiteral("agentId")).toString();
            if (agentId.isEmpty()) {
                continue;
            }
            const QString id = member.value(QStringLiteral("id")).toString();
            if (boundBy.contains(agentId)) {
                return QStringLiteral("%1 and %2 are the same saved Agent. A swarm holds each Agent once.").arg(boundBy.value(agentId), id);
            }
            boundBy.insert(agentId, id);
        }
    }
    if (document.contains(kIdentities) && !isNull(document.value(kIdentities))) {
        if (!isMap(document.value(kIdentities))) {
            return QStringLiteral("identities must be a block of agent: identity.");
        }
        const Map identities = document.value(kIdentities).toMap();
        for (auto entry = identities.constBegin(); entry != identities.constEnd(); ++entry) {
            if (entry.value().typeId() != QMetaType::QString || entry.value().toString().size() < 8 || entry.value().toString().size() > 64) {
                return QStringLiteral("identities.%1 must be an identity id.").arg(entry.key());
            }
        }
    }
    if (document.contains(kFixtures) && !isNull(document.value(kFixtures))) {
        if (!isMap(document.value(kFixtures))) {
            return QStringLiteral("fixtures must be a block of scope: files.");
        }
        const Map fixtures = document.value(kFixtures).toMap();
        for (auto entry = fixtures.constBegin(); entry != fixtures.constEnd(); ++entry) {
            if (!isList(entry.value()) || entry.value().toList().size() > kFixtureFiles) {
                return QStringLiteral("fixtures.%1 must be a list of at most %2 files.").arg(entry.key()).arg(kFixtureFiles);
            }
            for (const QVariant &item : entry.value().toList()) {
                const Map file = item.toMap();
                if (!isMap(item) || fixtureName(file.value(QStringLiteral("name")).toString()).isEmpty()
                    || file.value(QStringLiteral("text")).typeId() != QMetaType::QString
                    || file.value(QStringLiteral("text")).toString().toUtf8().size() > kFixtureBytes) {
                    return QStringLiteral("fixtures.%1 has a file without a plain name and text under 200 KB.").arg(entry.key());
                }
            }
        }
    }
    return std::nullopt;
}

// Fills in the parts a document may leave out, without touching content.
Map normalizedEnvelope(Map document)
{
    document.insert(QStringLiteral("contract"), StudioDocument::contractName);
    document.insert(QStringLiteral("version"), StudioDocument::contractVersion);
    for (const QString &key : {kPersonalities, kSketch, kVariants, kIdentities, kFixtures, kPresentation}) {
        if (!isMap(document.value(key))) {
            document.insert(key, Map{});
        }
    }
    Map harness = document.value(kHarness).toMap();
    if (!isList(harness.value(kMembers))) {
        harness.insert(kMembers, List{});
    }
    if (!isList(harness.value(kConnections))) {
        harness.insert(kConnections, List{});
    }
    document.insert(kHarness, harness);
    Map sketch = document.value(kSketch).toMap();
    if (!isList(sketch.value(kConnections))) {
        sketch.insert(kConnections, List{});
    }
    document.insert(kSketch, sketch);
    return document;
}

Result documentReplace(const Map &document, const Map &command)
{
    if (!isMap(command.value(QStringLiteral("document")))) {
        return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("document.replace needs a document."));
    }
    const Map candidate = command.value(QStringLiteral("document")).toMap();
    if (const auto problem = shapeProblem(candidate)) {
        return refused(QStringLiteral("INVALID_COMMAND"), *problem);
    }
    Map next = normalizedEnvelope(candidate);
    // Positions of agents that no longer exist go; new ones get a place.
    const QStringList ids = StudioDocument::memberIds(next);
    Map nodes = nodePositions(next);
    for (const QString &id : nodes.keys()) {
        if (!ids.contains(id)) {
            nodes.remove(id);
        }
    }
    next = withNodePositions(next, nodes);
    for (const QString &id : ids) {
        if (!nodes.contains(id)) {
            const QPointF at = freePlace(next);
            nodes.insert(id, Map{{QStringLiteral("x"), at.x()}, {QStringLiteral("y"), at.y()}});
            next = withNodePositions(next, nodes);
        }
    }
    if (next == document) {
        return refused(QStringLiteral("NO_CHANGE"), QStringLiteral("Nothing changed."));
    }
    const QString summary = text(command, QStringLiteral("summary"));
    return done(next, summary.isEmpty() ? QStringLiteral("Edited the definition") : summary, {QStringLiteral("@swarm")});
}
}

// ---- StudioDocument --------------------------------------------------------

namespace StudioDocument
{
QVariantMap blank(const QString &title)
{
    const QString name = oneLine(title).left(200);
    Map harness{
        {QStringLiteral("id"), slug(name, QStringLiteral("studio-draft"))},
        {QStringLiteral("revision"), 1},
        {QStringLiteral("coordinator"), QString()},
        {QStringLiteral("objective"), Map{
            {QStringLiteral("title"), kStarterObjectiveTitle},
            {QStringLiteral("objective"), kStarterObjective},
            {QStringLiteral("acceptanceCriteria"), List{kStarterCriterion}},
        }},
        {QStringLiteral("libraries"), Map{}},
        {QStringLiteral("limits"), Map{{QStringLiteral("budgetMicros"), kDefaultRunBudget}, {QStringLiteral("maxTasks"), 8}}},
        {kMembers, List{}},
        {kConnections, List{}},
    };
    if (!name.isEmpty()) {
        harness.insert(QStringLiteral("title"), name);
    }
    return normalizedEnvelope({{kHarness, harness}});
}

QString toYaml(const QVariantMap &document, bool withPresentation)
{
    static const QStringList order{
        QStringLiteral("contract"), QStringLiteral("version"), QStringLiteral("id"), QStringLiteral("revision"), QStringLiteral("name"),
        QStringLiteral("title"), QStringLiteral("description"), QStringLiteral("role"), QStringLiteral("summary"), QStringLiteral("coordinator"),
        QStringLiteral("objective"), QStringLiteral("acceptanceCriteria"), QStringLiteral("libraries"), QStringLiteral("limits"),
        QStringLiteral("agentId"), QStringLiteral("agentVersion"), QStringLiteral("personality"), QStringLiteral("engine"),
        QStringLiteral("provider"), QStringLiteral("model"), QStringLiteral("maxOutputTokens"), QStringLiteral("temperature"),
        QStringLiteral("permissions"), QStringLiteral("memory"), QStringLiteral("budgetMicros"), QStringLiteral("maxTasks"),
        QStringLiteral("maxAttempts"), QStringLiteral("from"), QStringLiteral("to"), QStringLiteral("kind"), QStringLiteral("capabilities"),
        QStringLiteral("share"), QStringLiteral("maxRounds"), QStringLiteral("note"), QStringLiteral("value"), QStringLiteral("text"),
        QStringLiteral("instructions"), QStringLiteral("extensions"),
        kHarness, kMembers, kConnections, kPersonalities, kSketch, kVariants, kIdentities, kFixtures, QStringLiteral("name"), kPresentation,
        QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("zoom"),
    };
    Map out{
        {QStringLiteral("contract"), contractName},
        {QStringLiteral("version"), contractVersion},
        {kHarness, harnessOf(document)},
    };
    if (!document.value(kPersonalities).toMap().isEmpty()) {
        out.insert(kPersonalities, document.value(kPersonalities));
    }
    if (!sketchedConnections(document).isEmpty()) {
        out.insert(kSketch, Map{{kConnections, sketchedConnections(document)}});
    }
    if (!document.value(kVariants).toMap().isEmpty()) {
        out.insert(kVariants, document.value(kVariants));
    }
    if (!document.value(kIdentities).toMap().isEmpty()) {
        out.insert(kIdentities, document.value(kIdentities));
    }
    if (!document.value(kFixtures).toMap().isEmpty()) {
        out.insert(kFixtures, document.value(kFixtures));
    }
    if (withPresentation && !document.value(kPresentation).toMap().isEmpty()) {
        out.insert(kPresentation, document.value(kPresentation));
    }
    return StudioYaml::write(out, order);
}

std::optional<QVariantMap> fromYaml(const QString &text, const QVariantMap &base, StudioYaml::Error *error)
{
    const auto fail = [&](const QString &message) {
        if (error) {
            *error = {0, 0, message};
        }
        return std::nullopt;
    };
    const auto parsed = StudioYaml::parse(text, error);
    if (!parsed) {
        return std::nullopt;
    }
    if (!isMap(*parsed)) {
        return fail(QStringLiteral("A Studio definition is a block of keys, starting with \"harness:\"."));
    }
    Map document = parsed->toMap();
    // A bare archivist.harness definition is the harness of a document.
    if (!document.contains(kHarness) && (document.contains(kMembers) || document.value(QStringLiteral("contract")).toString() == HarnessSpec::contractName)) {
        Map wrapped = base;
        wrapped.insert(kHarness, document);
        document = wrapped;
    } else {
        if (!document.contains(kPresentation) && base.contains(kPresentation)) {
            document.insert(kPresentation, base.value(kPresentation));
        }
    }
    if (const auto problem = shapeProblem(document)) {
        return fail(*problem);
    }
    return normalizedEnvelope(document);
}

std::optional<QVariantMap> fromHarnessFile(const QVariantMap &harness, const QString &personalityDirectory, QString *error)
{
    Map clean = harness;
    clean.remove(QStringLiteral("specHash"));
    clean.remove(QStringLiteral("$schema"));
    Map document = normalizedEnvelope({{kHarness, clean}});
    if (const auto problem = shapeProblem(document)) {
        if (error) {
            *error = *problem;
        }
        return std::nullopt;
    }
    Map personalities;
    for (const QVariant &item : membersOf(document)) {
        const QString id = personalityIdOf(item.toMap());
        if (id.isEmpty() || personalities.contains(id)) {
            continue;
        }
        QString reason;
        const auto asset = PersonalityAssets::load(personalityDirectory, id, &reason);
        if (!asset) {
            if (error) {
                *error = reason;
            }
            return std::nullopt;
        }
        personalities.insert(id, Map{
            {QStringLiteral("version"), asset->value(QStringLiteral("version"))},
            {QStringLiteral("title"), asset->value(QStringLiteral("title"))},
            {QStringLiteral("role"), asset->value(QStringLiteral("role"))},
            {QStringLiteral("summary"), asset->value(QStringLiteral("summary"))},
            {QStringLiteral("text"), asset->value(QStringLiteral("personality"))},
            {QStringLiteral("instructions"), asset->value(QStringLiteral("instructions"))},
            {QStringLiteral("extensions"), asset->value(QStringLiteral("extensions")).toMap()},
        });
    }
    document.insert(kPersonalities, personalities);
    // A file locks personalities by hash; the draft owns its copies now.
    List members = membersOf(document);
    for (QVariant &item : members) {
        Map member = item.toMap();
        Map personality = member.value(QStringLiteral("personality")).toMap();
        if (personality.remove(QStringLiteral("sha256")) > 0) {
            member.insert(QStringLiteral("personality"), personality);
            item = member;
        }
    }
    document = withMembers(document, members);
    const StudioCommands::Result arrangedResult = StudioCommands::apply(document, {{QStringLiteral("op"), QStringLiteral("layout.arrange")}});
    return arrangedResult.ok ? arrangedResult.document : document;
}

Validation validate(const QVariantMap &document)
{
    Validation validation;
    if (const auto problem = shapeProblem(document)) {
        validation.issues.append(issue(QStringLiteral("error"), QStringLiteral("@swarm"), QString(), *problem));
        return validation;
    }
    const List memberList = membersOf(document);
    bool errors = false;
    if (memberList.isEmpty()) {
        validation.issues.append(issue(QStringLiteral("note"), QStringLiteral("@swarm"), kMembers, QStringLiteral("There are no agents yet."),
                                       QStringLiteral("Drag an agent onto the canvas, or ask Archivist for a team.")));
        return validation;
    }

    // Personalities: each built member names one, and it must be an asset
    // the runtime can load.
    const Map personalities = document.value(kPersonalities).toMap();
    QSet<QString> checked;
    for (const QVariant &item : memberList) {
        const Map current = item.toMap();
        const QString id = current.value(QStringLiteral("id")).toString();
        if (!current.value(QStringLiteral("agentId")).toString().isEmpty()) {
            continue;
        }
        const Map locked = current.value(QStringLiteral("personality")).toMap();
        const QString personalityId = locked.value(QStringLiteral("id")).toString();
        if (personalityId.isEmpty()) {
            continue; // the harness check reports it
        }
        if (!personalities.contains(personalityId)) {
            errors = true;
            validation.issues.append(issue(QStringLiteral("error"), QStringLiteral("@%1.personality").arg(id), QStringLiteral("personalities.%1").arg(personalityId),
                                           QStringLiteral("The personality \"%1\" isn't in this document.").arg(personalityId),
                                           QStringLiteral("Add it under personalities, or point the agent at one that exists.")));
            continue;
        }
        const Map personality = personalities.value(personalityId).toMap();
        if (locked.value(QStringLiteral("version")).toInt() != personality.value(QStringLiteral("version")).toInt()) {
            errors = true;
            validation.issues.append(issue(QStringLiteral("error"), QStringLiteral("@%1.personality").arg(id), QStringLiteral("personalities.%1.version").arg(personalityId),
                                           QStringLiteral("The agent names version %1 of \"%2\", but the personality is at version %3.")
                                               .arg(locked.value(QStringLiteral("version")).toInt()).arg(personalityId).arg(personality.value(QStringLiteral("version")).toInt()),
                                           QStringLiteral("Make the two version numbers match.")));
        }
        if (checked.contains(personalityId)) {
            continue;
        }
        checked.insert(personalityId);
        QString reason;
        if (!PersonalityAssets::parse(personalityFile(personalityId, personality), &reason)) {
            errors = true;
            validation.issues.append(issue(QStringLiteral("error"), QStringLiteral("@%1.personality").arg(id), QStringLiteral("personalities.%1").arg(personalityId), reason,
                                           QStringLiteral("Write who this agent is and how it works.")));
        }
    }

    // The harness: the runtime's own parser is the authority.
    QString specError;
    const auto spec = HarnessSpec::parse(harnessOf(document), &specError);
    if (!spec) {
        errors = true;
        validation.issues.append(issueFromSpecError(document, specError));
    }

    // Sketched relationships are shown, and never run.
    for (const QVariant &item : sketchedConnections(document)) {
        const Map connection = item.toMap();
        const QString kind = connection.value(QStringLiteral("kind")).toString();
        validation.issues.append(issue(
            QStringLiteral("note"), QStringLiteral("@%1").arg(connectionId(connection)), QStringLiteral("sketch.connections"),
            kind == HarnessSpec::informs
                ? QStringLiteral("The dashed line is only a note for now: it doesn't change what the agents do.")
                : QStringLiteral("\"%1\" isn't something agents can do yet, so tests ignore it.").arg(kind),
            QStringLiteral("Use \"Gives work to\" or \"Reviews\" for something they act on.")));
    }

    // A paid model without a known price is refused at launch.
    for (const QVariant &item : memberList) {
        const Map current = item.toMap();
        const Map engine = current.value(QStringLiteral("engine")).toMap();
        const QString provider = engine.value(QStringLiteral("provider")).toString();
        const QString model = engine.value(QStringLiteral("model")).toString();
        if (!provider.isEmpty() && !model.isEmpty() && AIProvider::isKnownProvider(provider) && AIProvider::isPaid(provider) && !ModelPrices::find(provider, model)) {
            validation.issues.append(issue(QStringLiteral("warning"), QStringLiteral("@%1.engine").arg(current.value(QStringLiteral("id")).toString()), QStringLiteral("engine.model"),
                                           QStringLiteral("Archivist has no list price for %1, so a paid run with it may be refused.").arg(model),
                                           QStringLiteral("Pick a model with a known price, or a local model.")));
        }
    }

    validation.executable = !errors && spec.has_value();
    if (validation.executable) {
        validation.spec = *spec;
    }
    return validation;
}

QHash<QString, QString> personalityFiles(const QVariantMap &document)
{
    QHash<QString, QString> files;
    const Map personalities = document.value(kPersonalities).toMap();
    for (const QVariant &item : membersOf(document)) {
        const QString id = personalityIdOf(item.toMap());
        if (!id.isEmpty() && personalities.contains(id) && !files.contains(id)) {
            files.insert(id, personalityFile(id, personalities.value(id).toMap()));
        }
    }
    return files;
}

QString definitionHash(const QVariantMap &document)
{
    const Map definition{
        {kHarness, harnessOf(document)},
        {kPersonalities, document.value(kPersonalities).toMap()},
        {kSketch, Map{{kConnections, sketchedConnections(document)}}},
        {kVariants, document.value(kVariants).toMap()},
    };
    return JsonValues::sha256Hex(QJsonDocument(QJsonObject::fromVariantMap(definition)).toJson(QJsonDocument::Compact));
}

QVariantList members(const QVariantMap &document)
{
    return membersOf(document);
}

QVariantMap member(const QVariantMap &document, const QString &memberId)
{
    const List list = membersOf(document);
    const int index = memberIndex(list, memberId);
    return index < 0 ? Map{} : list.at(index).toMap();
}

QStringList memberIds(const QVariantMap &document)
{
    QStringList ids;
    for (const QVariant &item : membersOf(document)) {
        ids.append(item.toMap().value(QStringLiteral("id")).toString());
    }
    return ids;
}

QVariantList connections(const QVariantMap &document)
{
    List out;
    for (const QVariant &item : executableConnections(document)) {
        Map connection = item.toMap();
        connection.insert(QStringLiteral("id"), connectionId(connection));
        connection.insert(QStringLiteral("executable"), true);
        out.append(connection);
    }
    for (const QVariant &item : sketchedConnections(document)) {
        Map connection = item.toMap();
        connection.insert(QStringLiteral("id"), connectionId(connection));
        connection.insert(QStringLiteral("executable"), false);
        out.append(connection);
    }
    return out;
}

std::optional<Target> parseTarget(const QString &reference)
{
    QString text = reference.trimmed();
    if (text.startsWith(QLatin1Char('@'))) {
        text.remove(0, 1);
    }
    if (text.isEmpty()) {
        return std::nullopt;
    }
    Target target;
    if (text == QStringLiteral("swarm")) {
        target.kind = QStringLiteral("swarm");
        return target;
    }
    const qsizetype arrow = text.indexOf(QStringLiteral("->"));
    if (arrow > 0) {
        target.kind = QStringLiteral("relationship");
        target.from = text.left(arrow);
        QString rest = text.mid(arrow + 2);
        const qsizetype colon = rest.indexOf(QLatin1Char(':'));
        if (colon >= 0) {
            target.relation = rest.mid(colon + 1);
            rest = rest.left(colon);
        }
        target.to = rest;
        if (!handlePattern().match(target.from).hasMatch() || !handlePattern().match(target.to).hasMatch()) {
            return std::nullopt;
        }
        return target;
    }
    const qsizetype dot = text.indexOf(QLatin1Char('.'));
    target.member = dot < 0 ? text : text.left(dot);
    if (!handlePattern().match(target.member).hasMatch()) {
        return std::nullopt;
    }
    if (dot < 0) {
        target.kind = QStringLiteral("agent");
        return target;
    }
    target.kind = QStringLiteral("field");
    target.field = text.mid(dot + 1);
    static const QStringList fields{QStringLiteral("personality"), QStringLiteral("instructions"), QStringLiteral("role"), QStringLiteral("summary"), QStringLiteral("engine"), QStringLiteral("tools"), QStringLiteral("memory")};
    return fields.contains(target.field) ? std::optional<Target>(target) : std::nullopt;
}

QString connectionIdFor(const QVariantMap &document, const Target &target)
{
    if (target.kind != QStringLiteral("relationship")) {
        return {};
    }
    const QString reference = target.relation.isEmpty()
        ? QStringLiteral("%1->%2").arg(target.from, target.to)
        : QStringLiteral("%1->%2:%3").arg(target.from, target.to, target.relation);
    const FoundConnection found = findConnection(document, reference);
    return found.found ? connectionId(found.connection) : QString();
}

QString targetLabel(const QVariantMap &document, const QString &reference)
{
    const auto target = parseTarget(reference);
    if (!target) {
        return reference;
    }
    if (target->kind == QStringLiteral("swarm")) {
        return QStringLiteral("The whole swarm");
    }
    if (target->kind == QStringLiteral("relationship")) {
        const QString id = connectionIdFor(document, *target);
        const QString kind = id.isEmpty() ? target->relation : id.mid(id.indexOf(QLatin1Char(':')) + 1);
        return QStringLiteral("%1 → %2%3").arg(memberName(document, target->from), memberName(document, target->to), kind.isEmpty() ? QString() : QStringLiteral(" · ") + kind);
    }
    const QString name = memberName(document, target->member);
    return target->kind == QStringLiteral("agent") ? name : QStringLiteral("%1 · %2").arg(name, target->field);
}

QStringList variantFields()
{
    return {QStringLiteral("personality"), QStringLiteral("instructions"), QStringLiteral("role"), QStringLiteral("summary")};
}

QVariantMap memberPersonality(const QVariantMap &document, const QString &memberId)
{
    return document.value(kPersonalities).toMap().value(personalityIdOf(member(document, memberId))).toMap();
}

QString fieldText(const QVariantMap &document, const QString &memberId, const QString &field)
{
    const Map personality = document.value(kPersonalities).toMap().value(personalityIdOf(member(document, memberId))).toMap();
    return personality.value(field == QStringLiteral("personality") ? QStringLiteral("text") : field).toString();
}

QVariantList variantsOf(const QVariantMap &document, const QString &memberId, const QString &field)
{
    const QString current = fieldText(document, memberId, field);
    List out;
    for (const QVariant &item : variantItems(document, memberId, field)) {
        Map variant = item.toMap();
        variant.insert(QStringLiteral("active"), variant.value(QStringLiteral("value")).toString() == current);
        out.append(variant);
    }
    return out;
}

QVariantMap graph(const QVariantMap &document, const Validation &validation)
{
    // Issues per agent and per relationship.
    QHash<QString, QList<Map>> issuesFor;
    for (const QVariant &item : validation.issues) {
        const Map entry = item.toMap();
        const auto target = parseTarget(entry.value(QStringLiteral("target")).toString());
        if (!target) {
            continue;
        }
        if (target->kind == QStringLiteral("relationship")) {
            issuesFor[connectionIdFor(document, *target)].append(entry);
        } else if (!target->member.isEmpty()) {
            issuesFor[target->member].append(entry);
        }
    }
    const auto severityOf = [&](const QString &key) {
        QString worst;
        for (const Map &entry : issuesFor.value(key)) {
            const QString severity = entry.value(QStringLiteral("severity")).toString();
            if (severity == QStringLiteral("error")) {
                return severity;
            }
            if (severity == QStringLiteral("warning") || worst.isEmpty()) {
                worst = severity;
            }
        }
        return worst;
    };
    const auto messagesOf = [&](const QString &key) {
        List messages;
        for (const Map &entry : issuesFor.value(key)) {
            messages.append(entry);
        }
        return messages;
    };

    const Map positions = nodePositions(document);
    const QHash<QString, QPointF> fallback = arranged(document);
    const Map harness = harnessOf(document);
    const Map personalities = document.value(kPersonalities).toMap();
    const Map variants = document.value(kVariants).toMap();
    List nodes;
    for (const QVariant &item : membersOf(document)) {
        const Map current = item.toMap();
        const QString id = current.value(QStringLiteral("id")).toString();
        const Map personality = personalities.value(personalityIdOf(current)).toMap();
        const Map engine = current.value(QStringLiteral("engine")).toMap();
        const bool placed = positions.contains(id);
        const Map at = positions.value(id).toMap();
        int variantCount = 0;
        for (const QString &field : variantFields()) {
            variantCount += variants.value(variantKey(id, field)).toList().size();
        }
        nodes.append(Map{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), current.value(QStringLiteral("name")).toString().isEmpty() ? id : current.value(QStringLiteral("name")).toString()},
            {QStringLiteral("role"), personality.value(QStringLiteral("role")).toString()},
            {QStringLiteral("summary"), personality.value(QStringLiteral("summary")).toString()},
            {QStringLiteral("provider"), engine.value(QStringLiteral("provider")).toString()},
            {QStringLiteral("model"), engine.value(QStringLiteral("model")).toString()},
            {QStringLiteral("coordinator"), harness.value(QStringLiteral("coordinator")).toString() == id},
            {QStringLiteral("bound"), !current.value(QStringLiteral("agentId")).toString().isEmpty()},
            {QStringLiteral("agentId"), current.value(QStringLiteral("agentId")).toString()},
            {QStringLiteral("permissions"), current.value(QStringLiteral("permissions")).toList()},
            {QStringLiteral("scopes"), current.value(QStringLiteral("memory")).toMap().value(QStringLiteral("libraries")).toList()},
            {QStringLiteral("x"), placed ? at.value(QStringLiteral("x")).toDouble() : fallback.value(id).x()},
            {QStringLiteral("y"), placed ? at.value(QStringLiteral("y")).toDouble() : fallback.value(id).y()},
            {QStringLiteral("placed"), placed},
            {QStringLiteral("issues"), messagesOf(id)},
            {QStringLiteral("severity"), severityOf(id)},
            {QStringLiteral("variantCount"), variantCount},
        });
    }
    List edges;
    for (const QVariant &item : connections(document)) {
        const Map connection = item.toMap();
        const QString id = connection.value(QStringLiteral("id")).toString();
        const bool reviews = connection.value(QStringLiteral("kind")).toString() == HarnessSpec::reviews;
        edges.append(Map{
            {QStringLiteral("id"), id},
            {QStringLiteral("from"), connection.value(QStringLiteral("from"))},
            {QStringLiteral("to"), connection.value(QStringLiteral("to"))},
            {QStringLiteral("kind"), connection.value(QStringLiteral("kind"))},
            {QStringLiteral("executable"), connection.value(QStringLiteral("executable"))},
            {QStringLiteral("capabilities"), connection.value(QStringLiteral("capabilities")).toList()},
            {QStringLiteral("share"), connection.value(QStringLiteral("share")).toString().isEmpty() ? QStringLiteral("result_and_evidence") : connection.value(QStringLiteral("share")).toString()},
            {QStringLiteral("maxRounds"), reviews ? connection.value(QStringLiteral("maxRounds"), 2).toInt() : 0},
            {QStringLiteral("note"), connection.value(QStringLiteral("note")).toString()},
            {QStringLiteral("issues"), messagesOf(id)},
            {QStringLiteral("severity"), severityOf(id)},
        });
    }
    return {{QStringLiteral("nodes"), nodes}, {QStringLiteral("edges"), edges}};
}

QVariantList diff(const QVariantMap &before, const QVariantMap &after)
{
    List changes;
    const auto change = [&](const QString &target, const QVariantMap &document, const QString &kind, const QString &field, const QVariant &was, const QVariant &now) {
        changes.append(Map{
            {QStringLiteral("target"), target},
            {QStringLiteral("label"), targetLabel(document, target)},
            {QStringLiteral("change"), kind},
            {QStringLiteral("field"), field},
            {QStringLiteral("before"), was},
            {QStringLiteral("after"), now},
        });
    };
    const QStringList beforeIds = memberIds(before);
    const QStringList afterIds = memberIds(after);
    for (const QString &id : afterIds) {
        if (!beforeIds.contains(id)) {
            change(QStringLiteral("@%1").arg(id), after, QStringLiteral("added"), QString(), QVariant(), memberName(after, id));
        }
    }
    for (const QString &id : beforeIds) {
        if (!afterIds.contains(id)) {
            change(QStringLiteral("@%1").arg(id), before, QStringLiteral("removed"), QString(), memberName(before, id), QVariant());
            continue;
        }
        const Map was = member(before, id);
        const Map now = member(after, id);
        if (was.value(QStringLiteral("name")) != now.value(QStringLiteral("name"))) {
            change(QStringLiteral("@%1").arg(id), after, QStringLiteral("changed"), QStringLiteral("name"), was.value(QStringLiteral("name")), now.value(QStringLiteral("name")));
        }
        for (const QString &field : variantFields()) {
            const QString wasText = fieldText(before, id, field);
            const QString nowText = fieldText(after, id, field);
            if (wasText != nowText) {
                change(QStringLiteral("@%1.%2").arg(id, field), after, QStringLiteral("changed"), field, wasText, nowText);
            }
        }
        if (was.value(QStringLiteral("engine")) != now.value(QStringLiteral("engine")) || was.value(QStringLiteral("agentId")) != now.value(QStringLiteral("agentId"))) {
            const auto words = [](const Map &m) {
                const Map engine = m.value(QStringLiteral("engine")).toMap();
                return m.value(QStringLiteral("agentId")).toString().isEmpty()
                    ? QStringLiteral("%1 · %2").arg(engine.value(QStringLiteral("provider")).toString(), engine.value(QStringLiteral("model")).toString())
                    : QStringLiteral("an existing Agent");
            };
            change(QStringLiteral("@%1.engine").arg(id), after, QStringLiteral("changed"), QStringLiteral("engine"), words(was), words(now));
        }
        if (was.value(QStringLiteral("permissions")) != now.value(QStringLiteral("permissions")) || was.value(QStringLiteral("budgetMicros")) != now.value(QStringLiteral("budgetMicros"))
            || was.value(QStringLiteral("maxAttempts")) != now.value(QStringLiteral("maxAttempts"))) {
            change(QStringLiteral("@%1.tools").arg(id), after, QStringLiteral("changed"), QStringLiteral("tools"),
                   stringList(was.value(QStringLiteral("permissions"))).join(QStringLiteral(", ")), stringList(now.value(QStringLiteral("permissions"))).join(QStringLiteral(", ")));
        }
        if (was.value(QStringLiteral("memory")) != now.value(QStringLiteral("memory"))) {
            change(QStringLiteral("@%1.memory").arg(id), after, QStringLiteral("changed"), QStringLiteral("memory"),
                   stringList(was.value(QStringLiteral("memory")).toMap().value(QStringLiteral("libraries"))).join(QStringLiteral(", ")),
                   stringList(now.value(QStringLiteral("memory")).toMap().value(QStringLiteral("libraries"))).join(QStringLiteral(", ")));
        }
    }
    QHash<QString, Map> wasConnections;
    for (const QVariant &item : connections(before)) {
        wasConnections.insert(item.toMap().value(QStringLiteral("id")).toString(), item.toMap());
    }
    QSet<QString> seen;
    for (const QVariant &item : connections(after)) {
        const Map now = item.toMap();
        const QString id = now.value(QStringLiteral("id")).toString();
        seen.insert(id);
        if (!wasConnections.contains(id)) {
            change(QStringLiteral("@%1").arg(id), after, QStringLiteral("added"), QString(), QVariant(), now.value(QStringLiteral("kind")));
        } else if (wasConnections.value(id) != now) {
            change(QStringLiteral("@%1").arg(id), after, QStringLiteral("changed"), QStringLiteral("settings"), QVariant(), QVariant());
        }
    }
    for (auto was = wasConnections.constBegin(); was != wasConnections.constEnd(); ++was) {
        if (!seen.contains(was.key())) {
            change(QStringLiteral("@%1").arg(was.key()), before, QStringLiteral("removed"), QString(), was.value().value(QStringLiteral("kind")), QVariant());
        }
    }
    Map wasHarness = harnessOf(before);
    Map nowHarness = harnessOf(after);
    for (const QString &key : {kMembers, kConnections}) {
        wasHarness.remove(key);
        nowHarness.remove(key);
    }
    QStringList harnessKeys = wasHarness.keys() + nowHarness.keys();
    harnessKeys.removeDuplicates();
    harnessKeys.sort();
    for (const QString &key : std::as_const(harnessKeys)) {
        if (wasHarness.value(key) != nowHarness.value(key)) {
            const auto words = [](const QVariant &value) {
                return isMap(value) || isList(value) ? QString::fromUtf8(JsonValues::toJson(value)) : value.toString();
            };
            change(QStringLiteral("@swarm"), after, QStringLiteral("changed"), key, words(wasHarness.value(key)), words(nowHarness.value(key)));
        }
    }
    const Map wasVariants = before.value(kVariants).toMap();
    const Map nowVariants = after.value(kVariants).toMap();
    QStringList variantsKeys = wasVariants.keys() + nowVariants.keys();
    variantsKeys.removeDuplicates();
    variantsKeys.sort();
    for (const QString &key : std::as_const(variantsKeys)) {
        if (wasVariants.value(key) != nowVariants.value(key)) {
            change(QStringLiteral("@%1").arg(key), after, QStringLiteral("changed"), QStringLiteral("variants"),
                   wasVariants.value(key).toList().size(), nowVariants.value(key).toList().size());
        }
    }
    return changes;
}
}

// ---- StudioCommands --------------------------------------------------------

namespace StudioCommands
{
namespace
{
Result dispatch(const QVariantMap &input, const QVariantMap &command);
}

Result apply(const QVariantMap &input, const QVariantMap &command)
{
    Result result = dispatch(input, command);
    if (result.ok) {
        if (const auto credential = credentialProblem(result.document)) {
            return refused(QStringLiteral("CREDENTIAL_REFUSED"), *credential);
        }
        // Whatever made it (a command, a pasted YAML), the result must be
        // a document the Studio could have loaded.
        if (const auto problem = shapeProblem(result.document)) {
            return refused(QStringLiteral("INVALID_VALUE"), *problem);
        }
        result.document = withIdentities(result.document);
    }
    return result;
}

QVariantMap withIdentities(const QVariantMap &input)
{
    Map document = input;
    const Map stored = document.value(kIdentities).toMap();
    Map identities;
    // A saved Agent is its own identity. A member built here gets its own,
    // "member:<uuid>", so it can never take over a saved Agent's identity
    // (after it is unbound, say) or another member's (an edited YAML).
    QSet<QString> taken;
    for (const QVariant &item : membersOf(document)) {
        const QString agentId = item.toMap().value(QStringLiteral("agentId")).toString();
        if (!agentId.isEmpty()) {
            taken.insert(agentId);
        }
    }
    for (const QVariant &item : membersOf(document)) {
        const Map member = item.toMap();
        const QString id = member.value(QStringLiteral("id")).toString();
        const QString agentId = member.value(QStringLiteral("agentId")).toString();
        if (!agentId.isEmpty()) {
            identities.insert(id, agentId);
            continue;
        }
        const QString kept = stored.value(id).toString();
        if (kept.startsWith(QLatin1String(kMemberIdentityPrefix)) && !taken.contains(kept)) {
            identities.insert(id, kept);
            taken.insert(kept);
        } else {
            const QString fresh = QLatin1String(kMemberIdentityPrefix) + QUuid::createUuid().toString(QUuid::WithoutBraces);
            identities.insert(id, fresh);
            taken.insert(fresh);
        }
    }
    if (identities == stored && document.contains(kIdentities)) {
        return document;
    }
    document.insert(kIdentities, identities);
    return document;
}

QString identityOf(const QVariantMap &document, const QString &memberId)
{
    return document.value(kIdentities).toMap().value(memberId).toString();
}

namespace
{
Result dispatch(const QVariantMap &input, const QVariantMap &command)
{
    if (const auto problem = shapeProblem(input)) {
        return refused(QStringLiteral("INVALID_COMMAND"), *problem);
    }
    const Map document = normalizedEnvelope(input);
    const QString op = text(command, QStringLiteral("op"));
    if (op == QStringLiteral("agent.add")) return agentAdd(document, command);
    if (op == QStringLiteral("agent.remove")) return agentRemove(document, command);
    if (op == QStringLiteral("agent.rename")) return agentRename(document, command);
    if (op == QStringLiteral("agent.set")) return agentSet(document, command);
    if (op == QStringLiteral("agent.tune")) return agentTune(document, command);
    if (op == QStringLiteral("connection.add")) return connectionAdd(document, command);
    if (op == QStringLiteral("connection.set")) return connectionSet(document, command);
    if (op == QStringLiteral("connection.reverse")) return connectionReverse(document, command);
    if (op == QStringLiteral("connection.remove")) return connectionRemove(document, command);
    if (op == QStringLiteral("harness.set")) return harnessSet(document, command);
    if (op == QStringLiteral("library.add")) return libraryAdd(document, command);
    if (op == QStringLiteral("library.remove")) return libraryRemove(document, command);
    if (op == QStringLiteral("fixture.set")) return fixtureSet(document, command);
    if (op == QStringLiteral("fixture.remove")) return fixtureRemove(document, command);
    if (op == QStringLiteral("variant.save")) return variantSave(document, command);
    if (op == QStringLiteral("variant.use")) return variantUse(document, command);
    if (op == QStringLiteral("variant.rename")) return variantRename(document, command);
    if (op == QStringLiteral("variant.remove")) return variantRemove(document, command);
    if (op == QStringLiteral("layout.move")) return layoutMove(document, command);
    if (op == QStringLiteral("layout.recenter")) return layoutRecenter(document);
    if (op == QStringLiteral("layout.arrange")) return layoutArrange(document);
    if (op == QStringLiteral("layout.view")) return layoutView(document, command);
    if (op == QStringLiteral("document.replace")) return documentReplace(document, command);
    return refused(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Studio has no command \"%1\".").arg(op));
}
}

QVariantList catalog()
{
    const auto entry = [](const char *op, const char *summary, const char *fields) {
        return Map{{QStringLiteral("op"), QString::fromLatin1(op)}, {QStringLiteral("summary"), QString::fromLatin1(summary)}, {QStringLiteral("fields"), QString::fromLatin1(fields)}};
    };
    return {
        entry("agent.add", "Add an agent built here. Its behaviour is role (what it does, one line), personality (who it is) and instructions (how it works); leave any of them out to keep it neutral. With agentId, a saved Agent joins as itself instead.", "name, id?, agentId?, role?, personality?, instructions?, provider?, model?, permissions?, libraries?, coordinator?"),
        entry("agent.remove", "Remove an agent and its relationships.", "id"),
        entry("agent.rename", "Change an agent's id everywhere it is used.", "id, newId"),
        entry("agent.set", "Change one thing about an agent.", "id, field (name, role, personality, instructions, summary, provider, model, maxOutputTokens, temperature, permissions, libraries, budgetMicros, maxAttempts, coordinator), value"),
        entry("agent.tune", "Tune a built agent's personality extensions with Agent commands: trait.set {extension, trait, value 0..1}, trait.reset {extension}, extension.enable {extension, enabled}, preset.apply {extension, preset}.", "id, commands"),
        entry("connection.add", "Connect two agents.", "from, to, kind (delegates, reviews, informs), capabilities?, share?, maxRounds?, note?"),
        entry("connection.set", "Change one thing about a relationship.", "connection, field (kind, capabilities, share, maxRounds, budgetMicros, note), value"),
        entry("connection.reverse", "Swap a relationship's direction.", "connection"),
        entry("connection.remove", "Remove a relationship.", "connection"),
        entry("harness.set", "Change the swarm itself.", "field (id, title, description, objective, objectiveTitle, acceptanceCriteria, budgetMicros, maxTasks), value"),
        entry("library.add", "Declare a memory scope agents can be given.", "scope, description?"),
        entry("library.remove", "Remove a memory scope from the swarm and its agents.", "scope"),
        entry("fixture.set", "Add or replace a test file a memory scope starts with in test runs (never the person's Library).", "scope, name (a plain file name), text"),
        entry("fixture.remove", "Remove a test file from a memory scope.", "scope, name"),
        entry("variant.save", "Save a named alternative of a text field.", "target (@agent.personality, .role or .summary), name, value?"),
        entry("variant.use", "Switch a field to a saved variant; unsaved text is kept as a variant.", "target, name"),
        entry("variant.rename", "Rename a variant.", "target, name, newName"),
        entry("variant.remove", "Remove a variant.", "target, name"),
        entry("layout.move", "Move agents on the canvas, only when the person asks for a place.", "positions {id: {x, y}}"),
        entry("layout.recenter", "Move the whole graph so its middle is the origin.", ""),
        entry("layout.arrange", "Lay the team out as an org chart: whoever gives work on top.", ""),
        entry("layout.view", "Remember the camera and grid snapping.", "camera? {x, y, zoom}, snap?"),
        entry("document.replace", "Replace the whole document (the YAML editor).", "document"),
    };
}
}
