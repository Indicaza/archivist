#include "lesson_composer.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <map>

namespace Tutorials::Compose
{
namespace
{
// Said on a step only the person can do, when Archivist shows the lesson.
const QString yoursNarration = QStringLiteral("Only you can do this step. Archivist waits for you.");

QStringList idWords(const QString &id)
{
    static const QRegularExpression separators(QStringLiteral("[^a-z0-9]+"));
    QStringList out;
    for (const QString &word : id.toLower().split(separators, Qt::SkipEmptyParts)) {
        if (word.size() >= 3) {
            out.append(word);
        }
    }
    return out;
}

// Registered actions that share a word with what was asked for, best first.
QStringList alternativesFor(const QString &asked, const Capabilities::Registry &registry)
{
    const QStringList words = idWords(asked);
    QList<QPair<int, QString>> scored;
    for (const Capabilities::Capability &capability : registry.capabilities) {
        for (const Capabilities::Action &action : capability.actions) {
            const QStringList candidate = idWords(action.id + QLatin1Char(' ') + action.title);
            int score = 0;
            for (const QString &word : words) {
                score += std::any_of(candidate.cbegin(), candidate.cend(), [&](const QString &other) {
                    return other.startsWith(word) || word.startsWith(other);
                }) ? 1 : 0;
            }
            if (score > 0) {
                scored.append({score, action.id});
            }
        }
    }
    std::stable_sort(scored.begin(), scored.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    QStringList out;
    for (const auto &entry : scored) {
        if (out.size() == 3) {
            break;
        }
        out.append(entry.second);
    }
    return out;
}

// The registered action that makes a state true, preferring one Archivist
// may perform and one without parameters.
const Capabilities::Action *producerOf(const QString &state, const Capabilities::Registry &registry)
{
    const Capabilities::Action *best = nullptr;
    for (const Capabilities::Capability &capability : registry.capabilities) {
        for (const Capabilities::Action &action : capability.actions) {
            if (action.produces != state || !action.parameters.isEmpty()) {
                continue;
            }
            if (!best || (action.performable() && !best->performable())) {
                best = &action;
            }
        }
    }
    return best;
}

struct Planned
{
    Capabilities::Action action;
    QString title;
    QString body;
    // 1-based request step; 0 for an added prerequisite.
    int requestStep = 0;
};

// Adds what `action` needs before it, recursively. Returns false (with an
// issue) when a precondition has no registered way to become true.
bool planPrerequisites(const Capabilities::Action &action, int requestStep, const Capabilities::Registry &registry,
                       const QHash<QString, bool> &states, QSet<QString> &produced, QList<Planned> &plan,
                       QVariantList &added, QList<Issue> &errors, int depth)
{
    for (const QString &state : action.preconditions) {
        if (produced.contains(state) || states.value(state, false)) {
            continue;
        }
        const Capabilities::Action *producer = depth < 4 ? producerOf(state, registry) : nullptr;
        if (!producer) {
            const Capabilities::State *known = registry.state(state);
            errors.append({requestStep, action.id,
                           QStringLiteral("Needs \"%1\" first (%2), and no registered action makes that true.")
                               .arg(state, known ? known->unmet : QString()),
                           {}});
            return false;
        }
        if (!planPrerequisites(*producer, requestStep, registry, states, produced, plan, added, errors, depth + 1)) {
            return false;
        }
        plan.append({*producer, producer->title, producer->instruction, 0});
        produced.insert(state);
        const Capabilities::State *known = registry.state(state);
        added.append(QVariantMap{
            {QStringLiteral("beforeStep"), requestStep},
            {QStringLiteral("action"), producer->id},
            {QStringLiteral("title"), producer->title},
            {QStringLiteral("because"), known ? known->unmet : state},
        });
    }
    return true;
}

Step stepFor(const Planned &planned, int index)
{
    const Capabilities::Action &action = planned.action;
    Step step;
    step.id = QStringLiteral("s%1").arg(index + 1);
    step.target = action.target;
    step.title = planned.title;
    step.body = planned.body;
    step.doneWhen = action.produces.isEmpty() ? QStringLiteral("always") : action.produces;
    step.fallback = action.fallback;
    if (action.performable()) {
        step.demo = {action.operation, action.argument, action.narration};
    } else if (!action.produces.isEmpty()) {
        // Shown, never done: the person's step (a folder, a key).
        step.demo = {QStringLiteral("simulate"), QString(), yoursNarration};
    }
    return step;
}
} // namespace

QVariantMap Issue::toVariant() const
{
    QVariantMap out{
        {QStringLiteral("step"), step},
        {QStringLiteral("reason"), reason},
    };
    if (!action.isEmpty()) {
        out.insert(QStringLiteral("action"), action);
    }
    if (!alternatives.isEmpty()) {
        out.insert(QStringLiteral("alternatives"), alternatives);
    }
    return out;
}

QString lessonIdFor(const Request &request)
{
    QStringList parts{request.title, request.summary};
    for (const StepRequest &step : request.steps) {
        parts << step.action << QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(step.arguments)).toJson(QJsonDocument::Compact))
              << step.title << step.explanation;
    }
    const QByteArray hash = QCryptographicHash::hash(parts.join(QChar(0x1f)).toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("composed-") + QString::fromLatin1(hash.left(10));
}

Result compose(const Request &request, const Capabilities::Registry &registry, const QHash<QString, bool> &states)
{
    Result result;
    const QString title = request.title.trimmed();
    if (title.isEmpty() || title.size() > 80) {
        result.errors.append({0, {}, QStringLiteral("The lesson needs a title of at most 80 characters."), {}});
    }
    if (request.steps.isEmpty()) {
        result.errors.append({0, {}, QStringLiteral("The lesson needs at least one step."), {}});
    }
    if (request.steps.size() > maximumSteps) {
        result.errors.append({0, {}, QStringLiteral("At most %1 steps; split it into two lessons.").arg(maximumSteps), {}});
    }

    QList<Planned> plan;
    QSet<QString> produced;
    for (int i = 0; i < request.steps.size() && i < maximumSteps; ++i) {
        const StepRequest &asked = request.steps.at(i);
        const int number = i + 1;
        const Capabilities::Action *registered = registry.action(asked.action);
        if (!registered) {
            result.errors.append({number, asked.action, QStringLiteral("Unknown action: only registered actions can be used."),
                                  alternativesFor(asked.action, registry)});
            continue;
        }
        QString bindError;
        const std::optional<Capabilities::Action> bound = Capabilities::bind(*registered, asked.arguments, &bindError);
        if (!bound) {
            result.errors.append({number, asked.action, bindError, {}});
            continue;
        }
        const QString stepTitle = asked.title.trimmed().isEmpty() ? bound->title : asked.title.trimmed();
        const QString body = asked.explanation.trimmed().isEmpty() ? bound->instruction : asked.explanation.trimmed();
        if (stepTitle.size() > maxStepTitleLength) {
            result.errors.append({number, asked.action, QStringLiteral("The title is longer than %1 characters.").arg(maxStepTitleLength), {}});
        }
        if (body.size() > maxStepBodyLength) {
            result.errors.append({number, asked.action, QStringLiteral("The explanation is longer than %1 characters: one short instruction.").arg(maxStepBodyLength), {}});
        }
        if (!planPrerequisites(*bound, number, registry, states, produced, plan, result.added, result.errors, 0)) {
            continue;
        }
        plan.append({*bound, stepTitle, body, number});
        if (!bound->produces.isEmpty()) {
            produced.insert(bound->produces);
        }
    }
    if (!result.errors.isEmpty()) {
        return result;
    }

    Lesson lesson;
    lesson.id = lessonIdFor(request);
    lesson.kind = QStringLiteral("task");
    lesson.chapter = QStringLiteral("Your lessons");
    lesson.title = title;
    lesson.summary = request.summary.trimmed();
    for (int i = 0; i < plan.size(); ++i) {
        const Planned &planned = plan.at(i);
        lesson.steps.append(stepFor(planned, i));
        if (!lesson.capabilities.contains(planned.action.capabilityId)) {
            lesson.capabilities.append(planned.action.capabilityId);
        }
        if (!planned.action.produces.isEmpty() && states.value(planned.action.produces, false)) {
            const Capabilities::State *state = registry.state(planned.action.produces);
            result.alreadyDone.append(QVariantMap{
                {QStringLiteral("step"), i + 1},
                {QStringLiteral("action"), planned.action.id},
                {QStringLiteral("title"), planned.title},
                {QStringLiteral("reason"), state ? state->summary : planned.action.produces},
            });
        }
    }

    // The same validation a built-in lesson gets.
    Catalog check;
    for (const Capabilities::Capability &capability : registry.capabilities) {
        check.capabilities.append({capability.id, capability.title, capability.summary});
    }
    check.lessons.append(lesson);
    for (const QString &error : validate(check)) {
        result.errors.append({0, {}, error, {}});
    }
    if (!result.errors.isEmpty()) {
        return result;
    }
    result.ok = true;
    result.lesson = lesson;
    return result;
}
} // namespace Tutorials::Compose

namespace Tutorials::Composed
{
namespace
{
struct Entry
{
    Lesson lesson;
    bool saved = false;
};

QMutex &mutex()
{
    static QMutex instance;
    return instance;
}

std::map<QString, Entry> &entries()
{
    static std::map<QString, Entry> instance;
    return instance;
}
} // namespace

void add(const Lesson &lesson, bool saved)
{
    QMutexLocker lock(&mutex());
    Entry &entry = entries()[lesson.id];
    entry.lesson = lesson;
    entry.saved = entry.saved || saved;
}

std::optional<Lesson> find(const QString &lessonId)
{
    QMutexLocker lock(&mutex());
    const auto found = entries().find(lessonId);
    if (found == entries().end()) {
        return std::nullopt;
    }
    return found->second.lesson;
}

bool isSaved(const QString &lessonId)
{
    QMutexLocker lock(&mutex());
    const auto found = entries().find(lessonId);
    return found != entries().end() && found->second.saved;
}

bool markSaved(const QString &lessonId, bool saved)
{
    QMutexLocker lock(&mutex());
    const auto found = entries().find(lessonId);
    if (found == entries().end()) {
        return false;
    }
    found->second.saved = saved;
    return true;
}

void remove(const QString &lessonId)
{
    QMutexLocker lock(&mutex());
    entries().erase(lessonId);
}

QList<Lesson> saved()
{
    QMutexLocker lock(&mutex());
    QList<Lesson> out;
    for (const auto &[id, entry] : entries()) {
        if (entry.saved) {
            out.append(entry.lesson);
        }
    }
    return out;
}

void clear()
{
    QMutexLocker lock(&mutex());
    entries().clear();
}
} // namespace Tutorials::Composed

namespace Tutorials::Session
{
namespace
{
QMutex &mutex()
{
    static QMutex instance;
    return instance;
}

QVariantMap &status()
{
    static QVariantMap instance;
    return instance;
}
} // namespace

void report(const QVariantMap &current)
{
    QMutexLocker lock(&mutex());
    status() = current;
}

QVariantMap current()
{
    QMutexLocker lock(&mutex());
    return status();
}

void clear()
{
    QMutexLocker lock(&mutex());
    status().clear();
}
} // namespace Tutorials::Session
