#include "tutorial_catalog.h"

#include "Core/Domains/Capabilities/capability_registry.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace Tutorials
{
namespace
{
QStringList stringList(const QJsonValue &value)
{
    QStringList out;
    for (const QJsonValue &item : value.toArray()) {
        const QString text = item.toString().trimmed();
        if (!text.isEmpty()) {
            out.append(text);
        }
    }
    return out;
}

Step readStep(const QJsonObject &object)
{
    Step step;
    step.id = object.value(QStringLiteral("id")).toString().trimmed();
    step.target = object.value(QStringLiteral("target")).toString().trimmed();
    step.title = object.value(QStringLiteral("title")).toString().trimmed();
    step.body = object.value(QStringLiteral("body")).toString().trimmed();
    const QString doneWhen = object.value(QStringLiteral("doneWhen")).toString().trimmed();
    if (!doneWhen.isEmpty()) {
        step.doneWhen = doneWhen;
    }
    step.fallback = object.value(QStringLiteral("fallback")).toString().trimmed();
    const QJsonObject demo = object.value(QStringLiteral("demo")).toObject();
    step.demo.action = demo.value(QStringLiteral("action")).toString().trimmed();
    step.demo.argument = demo.value(QStringLiteral("argument")).toString().trimmed();
    step.demo.narration = demo.value(QStringLiteral("narration")).toString().trimmed();
    return step;
}

Lesson readLesson(const QJsonObject &object)
{
    Lesson lesson;
    lesson.id = object.value(QStringLiteral("id")).toString().trimmed();
    lesson.kind = object.value(QStringLiteral("kind")).toString().trimmed();
    lesson.chapter = object.value(QStringLiteral("chapter")).toString().trimmed();
    lesson.title = object.value(QStringLiteral("title")).toString().trimmed();
    lesson.summary = object.value(QStringLiteral("summary")).toString().trimmed();
    lesson.capabilities = stringList(object.value(QStringLiteral("capabilities")));
    lesson.keywords = stringList(object.value(QStringLiteral("keywords")));
    for (const QJsonValue &step : object.value(QStringLiteral("steps")).toArray()) {
        lesson.steps.append(readStep(step.toObject()));
    }
    return lesson;
}

bool containsAll(const QString &haystack, const QStringList &words)
{
    return std::all_of(words.cbegin(), words.cend(), [&](const QString &word) {
        return haystack.contains(word, Qt::CaseInsensitive);
    });
}
} // namespace

Lesson lessonFromJson(const QJsonObject &object)
{
    return readLesson(object);
}

QJsonObject lessonToJson(const Lesson &lesson)
{
    QJsonArray steps;
    for (const Step &step : lesson.steps) {
        QJsonObject row{
            {QStringLiteral("id"), step.id},
            {QStringLiteral("title"), step.title},
            {QStringLiteral("body"), step.body},
            {QStringLiteral("doneWhen"), step.doneWhen},
        };
        if (!step.target.isEmpty()) {
            row.insert(QStringLiteral("target"), step.target);
        }
        if (!step.fallback.isEmpty()) {
            row.insert(QStringLiteral("fallback"), step.fallback);
        }
        if (!step.demo.isEmpty()) {
            QJsonObject demo{{QStringLiteral("action"), step.demo.action}, {QStringLiteral("narration"), step.demo.narration}};
            if (!step.demo.argument.isEmpty()) {
                demo.insert(QStringLiteral("argument"), step.demo.argument);
            }
            row.insert(QStringLiteral("demo"), demo);
        }
        steps.append(row);
    }
    return {
        {QStringLiteral("id"), lesson.id},
        {QStringLiteral("kind"), lesson.kind},
        {QStringLiteral("chapter"), lesson.chapter},
        {QStringLiteral("title"), lesson.title},
        {QStringLiteral("summary"), lesson.summary},
        {QStringLiteral("capabilities"), QJsonArray::fromStringList(lesson.capabilities)},
        {QStringLiteral("keywords"), QJsonArray::fromStringList(lesson.keywords)},
        {QStringLiteral("steps"), steps},
    };
}

const Lesson *Catalog::lesson(const QString &id) const
{
    for (const Lesson &item : lessons) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

QStringList conditionIds()
{
    // The states the capability registry describes, plus "always" (wait
    // for Next). One list for lessons, the AI and the app.
    return QStringList{QStringLiteral("always")} + Capabilities::shared().stateIds();
}

QStringList lessonKinds()
{
    return {QStringLiteral("tour"), QStringLiteral("chapter"), QStringLiteral("task")};
}

QStringList demoActions()
{
    // The registry's operations, plus "simulate" (describe only).
    return Capabilities::operations() + QStringList{QStringLiteral("simulate")};
}

QStringList modes()
{
    return {QStringLiteral("guide"), QStringLiteral("demonstrate"), QStringLiteral("execute")};
}

bool demonstrable(const Lesson &lesson)
{
    return std::any_of(lesson.steps.cbegin(), lesson.steps.cend(), [](const Step &step) {
        return !step.demo.isEmpty();
    });
}

Catalog parse(const QByteArray &json)
{
    Catalog catalog;
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        catalog.errors.append(QStringLiteral("The lesson catalog isn't a JSON object: %1").arg(error.errorString()));
        return catalog;
    }
    const QJsonObject root = document.object();
    for (const QJsonValue &value : root.value(QStringLiteral("capabilities")).toArray()) {
        const QJsonObject object = value.toObject();
        catalog.capabilities.append({
            object.value(QStringLiteral("id")).toString().trimmed(),
            object.value(QStringLiteral("title")).toString().trimmed(),
            object.value(QStringLiteral("summary")).toString().trimmed(),
        });
    }
    for (const QJsonValue &value : root.value(QStringLiteral("lessons")).toArray()) {
        catalog.lessons.append(readLesson(value.toObject()));
    }
    catalog.errors.append(validate(catalog));
    return catalog;
}

QStringList validate(const Catalog &catalog)
{
    QStringList errors;
    const QStringList conditions = conditionIds();
    const QStringList kinds = lessonKinds();

    QSet<QString> capabilityIds;
    for (const Capability &capability : catalog.capabilities) {
        if (capability.id.isEmpty() || capability.title.isEmpty()) {
            errors.append(QStringLiteral("A capability needs an id and a title."));
        } else if (capabilityIds.contains(capability.id)) {
            errors.append(QStringLiteral("Capability %1 is listed twice.").arg(capability.id));
        }
        capabilityIds.insert(capability.id);
    }

    QSet<QString> lessonIds;
    int tours = 0;
    for (const Lesson &lesson : catalog.lessons) {
        const QString name = lesson.id.isEmpty() ? QStringLiteral("(no id)") : lesson.id;
        if (lesson.id.isEmpty() || lesson.title.isEmpty()) {
            errors.append(QStringLiteral("Lesson %1 needs an id and a title.").arg(name));
        } else if (lessonIds.contains(lesson.id)) {
            errors.append(QStringLiteral("Lesson %1 is listed twice.").arg(name));
        }
        lessonIds.insert(lesson.id);
        if (!kinds.contains(lesson.kind)) {
            errors.append(QStringLiteral("Lesson %1 has unknown kind \"%2\".").arg(name, lesson.kind));
        }
        if (lesson.kind == QLatin1String("tour")) {
            ++tours;
        }
        if (lesson.kind == QLatin1String("chapter") && lesson.chapter.isEmpty()) {
            errors.append(QStringLiteral("Chapter lesson %1 needs a chapter name.").arg(name));
        }
        if (lesson.capabilities.isEmpty()) {
            errors.append(QStringLiteral("Lesson %1 teaches no capability.").arg(name));
        }
        for (const QString &capability : lesson.capabilities) {
            if (!capabilityIds.contains(capability)) {
                errors.append(QStringLiteral("Lesson %1 names unknown capability %2.").arg(name, capability));
            }
        }
        if (lesson.steps.isEmpty()) {
            errors.append(QStringLiteral("Lesson %1 has no steps.").arg(name));
        }
        QSet<QString> stepIds;
        for (int i = 0; i < lesson.steps.size(); ++i) {
            const Step &step = lesson.steps.at(i);
            const QString where = QStringLiteral("%1 step %2").arg(name).arg(i + 1);
            if (step.id.isEmpty() || stepIds.contains(step.id)) {
                errors.append(QStringLiteral("%1 needs an id of its own.").arg(where));
            }
            stepIds.insert(step.id);
            if (step.title.isEmpty() || step.body.isEmpty()) {
                errors.append(QStringLiteral("%1 needs a title and a body.").arg(where));
            }
            // The lesson card shows one short line per step; details belong
            // in a fallback or in a conversation, not on the card.
            if (step.title.size() > maxStepTitleLength) {
                errors.append(QStringLiteral("%1 has a title over %2 characters.").arg(where).arg(maxStepTitleLength));
            }
            if (step.body.size() > maxStepBodyLength || step.fallback.size() > maxStepBodyLength
                || step.demo.narration.size() > maxStepBodyLength) {
                errors.append(QStringLiteral("%1 has a body, fallback or narration over %2 characters: keep it to one short line.")
                                  .arg(where).arg(maxStepBodyLength));
            }
            if (!conditions.contains(step.doneWhen)) {
                errors.append(QStringLiteral("%1 waits for unknown condition \"%2\".").arg(where, step.doneWhen));
            }
            // A step that waits for the person on a control needs another
            // way through when that control isn't there.
            if (!step.target.isEmpty() && step.doneWhen != QLatin1String("always") && step.fallback.isEmpty()) {
                errors.append(QStringLiteral("%1 waits on %2 but has no fallback.").arg(where, step.target));
            }
            if (!step.demo.isEmpty()) {
                if (!demoActions().contains(step.demo.action)) {
                    errors.append(QStringLiteral("%1 has unknown demo action \"%2\".").arg(where, step.demo.action));
                }
                if (step.demo.action == QLatin1String("panel") && step.demo.argument.isEmpty()) {
                    errors.append(QStringLiteral("%1 opens a panel but doesn't name it.").arg(where));
                }
                if (step.demo.narration.isEmpty()) {
                    errors.append(QStringLiteral("%1 has a demo with nothing to say.").arg(where));
                }
                // Only the person enters credentials.
                if (step.target.startsWith(QLatin1String("settings.ai.")) && step.demo.action != QLatin1String("simulate")) {
                    errors.append(QStringLiteral("%1 points at a credential control, so it can't be done for the person.").arg(where));
                }
            }
        }
    }
    if (tours > 1) {
        errors.append(QStringLiteral("Only one lesson can be the quick tour."));
    }
    return errors;
}

const Catalog &builtIn()
{
    static const Catalog catalog = [] {
        QFile file(QStringLiteral(":/archivist/tutorials/lessons.json"));
        if (!file.open(QIODevice::ReadOnly)) {
            Catalog missing;
            missing.errors.append(QStringLiteral("The built-in lesson catalog is missing."));
            return missing;
        }
        Catalog parsed = parse(file.readAll());
        // What lessons teach is the app's capability registry, not a list
        // of their own: lessons.json names capabilities by id only.
        if (parsed.capabilities.isEmpty()) {
            for (const Capabilities::Capability &capability : Capabilities::shared().capabilities) {
                parsed.capabilities.append({capability.id, capability.title, capability.summary});
            }
            parsed.errors = validate(parsed);
        }
        return parsed;
    }();
    return catalog;
}

QList<Lesson> search(const Catalog &catalog, const QString &query)
{
    const QStringList words = query.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.isEmpty()) {
        return catalog.lessons;
    }
    QList<Lesson> titleMatches;
    QList<Lesson> otherMatches;
    for (const Lesson &lesson : catalog.lessons) {
        if (containsAll(lesson.title, words)) {
            titleMatches.append(lesson);
            continue;
        }
        QStringList text{lesson.title, lesson.summary, lesson.chapter};
        text.append(lesson.keywords);
        for (const Capability &capability : catalog.capabilities) {
            if (lesson.capabilities.contains(capability.id)) {
                text.append(capability.title);
            }
        }
        if (containsAll(text.join(QLatin1Char(' ')), words)) {
            otherMatches.append(lesson);
        }
    }
    return titleMatches + otherMatches;
}

namespace
{
// Words that say nothing about what a person wants to do.
const QSet<QString> &ignoredWords()
{
    static const QSet<QString> words{
        QStringLiteral("the"), QStringLiteral("and"), QStringLiteral("how"), QStringLiteral("can"), QStringLiteral("you"),
        QStringLiteral("for"), QStringLiteral("with"), QStringLiteral("that"), QStringLiteral("this"), QStringLiteral("what"),
        QStringLiteral("where"), QStringLiteral("does"), QStringLiteral("into"), QStringLiteral("from"), QStringLiteral("want"),
        QStringLiteral("show"), QStringLiteral("use"), QStringLiteral("get"), QStringLiteral("make"), QStringLiteral("archivist"),
        QStringLiteral("app"), QStringLiteral("please"), QStringLiteral("way"), QStringLiteral("need"), QStringLiteral("are"),
        QStringLiteral("there"), QStringLiteral("your"), QStringLiteral("have"), QStringLiteral("just"), QStringLiteral("like"),
        QStringLiteral("know"), QStringLiteral("some"), QStringLiteral("any"), QStringLiteral("about"), QStringLiteral("would"),
        QStringLiteral("could"), QStringLiteral("should"), QStringLiteral("will"), QStringLiteral("when"), QStringLiteral("which"),
        QStringLiteral("give"), QStringLiteral("tell"), QStringLiteral("them"), QStringLiteral("then"), QStringLiteral("thing"),
        QStringLiteral("something"), QStringLiteral("able"), QStringLiteral("let"), QStringLiteral("its"), QStringLiteral("it's"),
    };
    return words;
}

// Lower-case words of at least three letters, with a rough stem, so
// "terminals" finds "terminal".
QStringList wordsOf(const QString &text, bool dropIgnored)
{
    static const QRegularExpression separators(QStringLiteral("[^\\p{L}\\p{N}]+"));
    QStringList out;
    for (const QString &raw : text.toLower().split(separators, Qt::SkipEmptyParts)) {
        if (dropIgnored && ignoredWords().contains(raw)) {
            continue;
        }
        QString word = raw;
        if (word.size() > 3 && word.endsWith(QLatin1Char('s')) && !word.endsWith(QLatin1String("ss"))) {
            word.chop(1);
        }
        if (word.size() >= 3 && !(dropIgnored && ignoredWords().contains(word)) && !out.contains(word)) {
            out.append(word);
        }
    }
    return out;
}

// Whole words only, so "open" doesn't find "OpenAI". A longer word may
// extend the question's ("split" finds "splitting", "work" finds
// "workspace"), but only from four letters up.
bool mentions(const QStringList &words, const QString &word)
{
    return std::any_of(words.cbegin(), words.cend(), [&](const QString &candidate) {
        return candidate == word || (word.size() >= 4 && candidate.startsWith(word));
    });
}
} // namespace

QList<Ranked> rankScored(const Catalog &catalog, const QString &question, int limit)
{
    const QStringList words = wordsOf(question, true);
    if (words.isEmpty() || limit <= 0) {
        return {};
    }

    struct Scored
    {
        int score;
        int order;
        QStringList matched;
    };
    QList<Scored> scored;
    int best = 0;
    for (int i = 0; i < catalog.lessons.size(); ++i) {
        const Lesson &lesson = catalog.lessons.at(i);
        QStringList other{lesson.summary, lesson.chapter};
        for (const Capability &capability : catalog.capabilities) {
            if (lesson.capabilities.contains(capability.id)) {
                other.append(capability.title);
            }
        }
        for (const Step &step : lesson.steps) {
            other.append(step.title);
        }
        const QStringList title = wordsOf(lesson.title, false);
        const QStringList keywords = wordsOf(lesson.keywords.join(QLatin1Char(' ')), false);
        const QStringList rest = wordsOf(other.join(QLatin1Char(' ')), false);
        Scored entry{0, i, {}};
        for (const QString &word : words) {
            const int points = mentions(title, word) ? 3 : mentions(keywords, word) ? 2 : mentions(rest, word) ? 1 : 0;
            if (points > 0) {
                entry.score += points;
                entry.matched.append(word);
            }
        }
        if (entry.score > 0) {
            best = std::max(best, entry.score);
            scored.append(entry);
        }
    }

    // A lesson must cover enough of the question to be the answer: one
    // stray shared word ("save", "open") isn't. Weaker matches than half the
    // best are left out rather than filling the list.
    const int wordsNeeded = std::max(1, int((words.size() + 2) / 3));
    scored.removeIf([&](const Scored &entry) {
        return entry.score < minimumRelevantScore || entry.matched.size() < wordsNeeded || entry.score * 2 < best;
    });
    std::stable_sort(scored.begin(), scored.end(), [](const Scored &a, const Scored &b) {
        return a.score != b.score ? a.score > b.score : a.order < b.order;
    });
    QList<Ranked> out;
    for (const Scored &entry : scored) {
        if (out.size() == limit) {
            break;
        }
        const double relevance = double(entry.matched.size()) / double(words.size());
        out.append({catalog.lessons.at(entry.order), entry.score, std::round(relevance * 100.0) / 100.0, entry.matched});
    }
    return out;
}

QList<Lesson> rank(const Catalog &catalog, const QString &question, int limit)
{
    QList<Lesson> out;
    for (const Ranked &entry : rankScored(catalog, question, limit)) {
        out.append(entry.lesson);
    }
    return out;
}

QString lessonLink(const QString &lessonId)
{
    return QStringLiteral("archivist://lesson/") + lessonId;
}

QString watchLink(const QString &lessonId)
{
    return lessonLink(lessonId) + QStringLiteral("/watch");
}

QString doLink(const QString &lessonId)
{
    return lessonLink(lessonId) + QStringLiteral("/do");
}

QVariantMap toVariant(const Step &step)
{
    return {
        {QStringLiteral("id"), step.id},
        {QStringLiteral("target"), step.target},
        {QStringLiteral("title"), step.title},
        {QStringLiteral("body"), step.body},
        {QStringLiteral("doneWhen"), step.doneWhen},
        {QStringLiteral("fallback"), step.fallback},
        {QStringLiteral("demo"), step.demo.isEmpty() ? QVariantMap{} : QVariantMap{
            {QStringLiteral("action"), step.demo.action},
            {QStringLiteral("argument"), step.demo.argument},
            {QStringLiteral("narration"), step.demo.narration},
        }},
    };
}

QVariantMap toVariant(const Lesson &lesson)
{
    return {
        {QStringLiteral("id"), lesson.id},
        {QStringLiteral("kind"), lesson.kind},
        {QStringLiteral("chapter"), lesson.chapter},
        {QStringLiteral("title"), lesson.title},
        {QStringLiteral("summary"), lesson.summary},
        {QStringLiteral("capabilities"), lesson.capabilities},
        {QStringLiteral("keywords"), lesson.keywords},
        {QStringLiteral("stepCount"), lesson.steps.size()},
        {QStringLiteral("demonstrable"), demonstrable(lesson)},
    };
}
} // namespace Tutorials
