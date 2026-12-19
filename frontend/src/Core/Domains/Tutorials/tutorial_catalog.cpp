#include "tutorial_catalog.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>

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
    return {
        QStringLiteral("always"),
        QStringLiteral("home-active"),
        QStringLiteral("workspace-active"),
        QStringLiteral("folder-open"),
        QStringLiteral("sidebar-open"),
        QStringLiteral("panels-split"),
        QStringLiteral("terminal-open"),
        QStringLiteral("settings-open"),
        QStringLiteral("settings-ai-providers"),
        QStringLiteral("ai-connected"),
    };
}

QStringList lessonKinds()
{
    return {QStringLiteral("tour"), QStringLiteral("chapter"), QStringLiteral("task")};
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
            if (!conditions.contains(step.doneWhen)) {
                errors.append(QStringLiteral("%1 waits for unknown condition \"%2\".").arg(where, step.doneWhen));
            }
            // A step that waits for the person on a control needs another
            // way through when that control isn't there.
            if (!step.target.isEmpty() && step.doneWhen != QLatin1String("always") && step.fallback.isEmpty()) {
                errors.append(QStringLiteral("%1 waits on %2 but has no fallback.").arg(where, step.target));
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
        return parse(file.readAll());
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

QVariantMap toVariant(const Step &step)
{
    return {
        {QStringLiteral("id"), step.id},
        {QStringLiteral("target"), step.target},
        {QStringLiteral("title"), step.title},
        {QStringLiteral("body"), step.body},
        {QStringLiteral("doneWhen"), step.doneWhen},
        {QStringLiteral("fallback"), step.fallback},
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
    };
}
} // namespace Tutorials
