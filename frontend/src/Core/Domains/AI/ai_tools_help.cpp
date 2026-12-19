// help_lessons: Archivist's own lessons, for "how do I ... in Archivist?"
// (onboarding milestone 4: tutorials from chat).
//
// The model explains from the lessons' real steps and links the guided
// version; it never describes a control that isn't in a lesson. Opening
// the guide is the person's click on the link, which the chat hands to the
// overlay only for a lesson that exists. Nothing here changes the app.
#include "ai_tools_definition.h"
#include "ai_tools_input.h"

#include "Core/Domains/Tutorials/tutorial_catalog.h"

using namespace AITools::Input;
using AITools::Context;

namespace
{
constexpr int maximumLessons = 3;

QVariantMap lessons(const QVariantMap &input, Context &)
{
    const QString question = input.value(QStringLiteral("question")).toString();
    QVariantList found;
    for (const Tutorials::Lesson &lesson : Tutorials::rank(Tutorials::builtIn(), question, maximumLessons)) {
        QVariantList steps;
        for (const Tutorials::Step &step : lesson.steps) {
            QVariantMap row{
                {QStringLiteral("title"), step.title},
                {QStringLiteral("instruction"), step.body},
            };
            if (!step.fallback.isEmpty()) {
                row.insert(QStringLiteral("otherWay"), step.fallback);
            }
            steps.append(row);
        }
        QVariantMap entry{
            {QStringLiteral("id"), lesson.id},
            {QStringLiteral("title"), lesson.title},
            {QStringLiteral("summary"), lesson.summary},
            {QStringLiteral("guideLink"), Tutorials::lessonLink(lesson.id)},
            {QStringLiteral("steps"), steps},
        };
        if (Tutorials::demonstrable(lesson)) {
            entry.insert(QStringLiteral("watchLink"), Tutorials::watchLink(lesson.id));
        }
        found.append(entry);
    }
    return {
        {QStringLiteral("lessons"), found},
        {QStringLiteral("note"),
         found.isEmpty()
             ? QStringLiteral("No lesson covers this. Say so plainly and suggest Help (F1). Don't describe controls you can't see here.")
             : QStringLiteral("Explain using these steps only. Offer the guided version with a Markdown link to guideLink, "
                              "for example [Walk me through it](archivist://lesson/<id>): it points at each control and waits for the person. "
                              "When a lesson has a watchLink, you may also offer [Show me](archivist://lesson/<id>/watch): Archivist does the "
                              "steps on a practice arrangement and puts everything back. Neither changes anything until the person clicks it.")},
    };
}
} // namespace

namespace AITools
{
QList<Definition> helpTools()
{
    QList<Definition> tools;
    tools.append({
        QStringLiteral("help_lessons"),
        QStringLiteral("Find Archivist Lessons"),
        QStringLiteral(
            "Find Archivist's own step-by-step lessons for doing something in this app (terminals, panels, layouts, "
            "the sidebar, Settings, connecting AI or an API key, conversations). Call it when the person asks how to do "
            "something in Archivist. Answer only from the returned steps and never name a button, menu or shortcut that "
            "isn't in them. Offer the guided version with a Markdown link to the lesson's guideLink."
        ),
        readOnlyPermission, helpMode,
        objectSchema({{QStringLiteral("question"), stringSchema(1, 500, QStringLiteral("What the person wants to do, in their words."))}},
                     {QStringLiteral("question")}),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, {QStringLiteral("question")});
            return QVariantMap{{QStringLiteral("question"), stringField(map, QStringLiteral("question"), 1, 500, true)}};
        },
        lessons,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("question")}); },
        [](const QVariantMap &output) {
            QStringList ids;
            for (const QVariant &lesson : output.value(QStringLiteral("lessons")).toList()) {
                ids.append(lesson.toMap().value(QStringLiteral("id")).toString());
            }
            return QVariantMap{
                {QStringLiteral("lessonCount"), ids.size()},
                {QStringLiteral("lessonIds"), ids},
            };
        },
    });
    return tools;
}
} // namespace AITools
