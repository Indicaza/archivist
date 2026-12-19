// Lessons and their runner (onboarding milestone 3): the built-in catalog
// is valid, validation catches stale or broken lessons, search finds the
// right lesson, and progress lives in a settings file in a temporary
// folder, never the person's own.

#include "App/Domains/Tutorials/tutorial_store.h"
#include "Core/Domains/Tutorials/lesson_composer.h"
#include "Core/Domains/Tutorials/tutorial_catalog.h"

#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QSet>
#include <QtTest>

#include <memory>

namespace
{
QByteArray lessonJson(const QString &stepJson, const QString &extra = {})
{
    return QStringLiteral(R"({
        "capabilities": [{"id": "cap", "title": "Capability"}],
        "lessons": [{"id": "one", "kind": "task", "title": "One", "capabilities": ["cap"], "steps": [%1]}%2]
    })").arg(stepJson, extra).toUtf8();
}

const QString goodStep = QStringLiteral(R"({"id": "a", "title": "A", "body": "Do A."})");

bool anyErrorContains(const QStringList &errors, const QString &text)
{
    for (const QString &error : errors) {
        if (error.contains(text)) {
            return true;
        }
    }
    return false;
}
} // namespace

class CoreTutorialsTest final : public QObject
{
    Q_OBJECT

    QTemporaryDir m_directory;

    std::unique_ptr<QSettings> freshSettings(const QString &name)
    {
        return std::make_unique<QSettings>(m_directory.filePath(name + QStringLiteral(".ini")), QSettings::IniFormat);
    }

private slots:
    void theBuiltInCatalogIsValid()
    {
        const Tutorials::Catalog &catalog = Tutorials::builtIn();
        QVERIFY2(catalog.errors.isEmpty(), qPrintable(catalog.errors.join(QLatin1Char('\n'))));
        QVERIFY(catalog.lesson(QStringLiteral("quick-tour")));
        QVERIFY(catalog.lesson(QStringLiteral("sidebar-terminal")));
        QVERIFY(catalog.lesson(QStringLiteral("connect-ai")));
    }

    // Help groups lessons by chapter; a lesson without one falls into "More
    // lessons", away from the lessons it belongs with.
    void everyLessonButTheTourSitsInARealChapter()
    {
        const Tutorials::Catalog &catalog = Tutorials::builtIn();
        QSet<QString> chapters;
        for (const Tutorials::Lesson &lesson : catalog.lessons) {
            if (lesson.kind == QLatin1String("chapter")) {
                chapters.insert(lesson.chapter);
            }
        }
        for (const Tutorials::Lesson &lesson : catalog.lessons) {
            if (lesson.kind != QLatin1String("tour")) {
                QVERIFY2(chapters.contains(lesson.chapter), qPrintable(lesson.id + QStringLiteral(": ") + lesson.chapter));
            }
        }
    }

    // The lesson the sprint is built around: folder, sidebar, split,
    // terminal, each waiting for the person to do it, each control with
    // another way through.
    void theSidebarTerminalLessonWaitsForEachAction()
    {
        const Tutorials::Lesson *lesson = Tutorials::builtIn().lesson(QStringLiteral("sidebar-terminal"));
        QVERIFY(lesson);
        QStringList waits;
        for (const Tutorials::Step &step : lesson->steps) {
            waits.append(step.doneWhen);
            if (!step.target.isEmpty() && step.doneWhen != QLatin1String("always")) {
                QVERIFY(!step.fallback.isEmpty());
            }
        }
        QCOMPARE(waits, (QStringList{
            QStringLiteral("folder-open"), QStringLiteral("workspace-active"), QStringLiteral("sidebar-open"), QStringLiteral("panels-split"),
            QStringLiteral("terminal-open"), QStringLiteral("always"),
        }));
    }

    void validationCatchesBrokenLessons()
    {
        QVERIFY(Tutorials::parse(lessonJson(goodStep)).errors.isEmpty());

        QVERIFY(anyErrorContains(Tutorials::parse("not json").errors, QStringLiteral("isn't a JSON object")));
        QVERIFY(anyErrorContains(Tutorials::parse(lessonJson({})).errors, QStringLiteral("has no steps")));
        QVERIFY(anyErrorContains(
            Tutorials::parse(lessonJson(QStringLiteral(R"({"id": "a", "title": "A", "body": "B", "doneWhen": "moon-full"})"))).errors,
            QStringLiteral("unknown condition \"moon-full\"")));
        QVERIFY(anyErrorContains(
            Tutorials::parse(lessonJson(QStringLiteral(R"({"id": "a", "title": "A", "body": "B", "target": "x", "doneWhen": "sidebar-open"})"))).errors,
            QStringLiteral("has no fallback")));
        QVERIFY(anyErrorContains(
            Tutorials::parse(lessonJson(goodStep + QStringLiteral(",") + goodStep)).errors,
            QStringLiteral("needs an id of its own")));
        QVERIFY(anyErrorContains(
            Tutorials::parse(lessonJson(QStringLiteral(R"({"id": "a", "title": "A"})"))).errors,
            QStringLiteral("needs a title and a body")));
        // One short line per step, so the card stays small.
        QVERIFY(anyErrorContains(
            Tutorials::parse(lessonJson(QStringLiteral(R"({"id": "a", "title": "A", "body": "%1"})").arg(QString(91, u'x')))).errors,
            QStringLiteral("keep it to one short line")));
        QVERIFY(anyErrorContains(
            Tutorials::parse(lessonJson(QStringLiteral(R"({"id": "a", "title": "%1", "body": "B"})").arg(QString(41, u'x')))).errors,
            QStringLiteral("has a title over 40 characters")));
        QVERIFY(anyErrorContains(
            Tutorials::parse(lessonJson(goodStep, QStringLiteral(R"(, {"id": "one", "kind": "task", "title": "Again", "capabilities": ["cap"], "steps": [%1]})").arg(goodStep))).errors,
            QStringLiteral("listed twice")));
        QVERIFY(anyErrorContains(
            Tutorials::parse(lessonJson(goodStep, QStringLiteral(R"(, {"id": "two", "kind": "task", "title": "Two", "capabilities": ["nope"], "steps": [%1]})").arg(goodStep))).errors,
            QStringLiteral("unknown capability nope")));
    }

    // Demos are the only actions a lesson can take, and only known ones;
    // a step on a credential control can never be done for the person.
    void demosAreCheckedAndNeverTouchCredentials()
    {
        const auto step = [](const QString &target, const QString &demo) {
            return QStringLiteral("{\"id\": \"a\", \"title\": \"A\", \"body\": \"B\"%1, \"demo\": %2}")
                .arg(target.isEmpty() ? QString() : QStringLiteral(", \"target\": \"%1\"").arg(target), demo);
        };
        const Tutorials::Catalog good = Tutorials::parse(lessonJson(step({}, QStringLiteral("{\"action\": \"split\", \"narration\": \"Splitting.\"}"))));
        QVERIFY2(good.errors.isEmpty(), qPrintable(good.errors.join(u'\n')));
        QVERIFY(Tutorials::demonstrable(good.lessons.first()));
        QCOMPARE(Tutorials::toVariant(good.lessons.first().steps.first()).value(QStringLiteral("demo")).toMap().value(QStringLiteral("action")).toString(),
                 QStringLiteral("split"));

        QVERIFY(anyErrorContains(Tutorials::parse(lessonJson(step({}, QStringLiteral("{\"action\": \"teleport\", \"narration\": \"Off.\"}")))).errors,
                                 QStringLiteral("unknown demo action \"teleport\"")));
        QVERIFY(anyErrorContains(Tutorials::parse(lessonJson(step({}, QStringLiteral("{\"action\": \"panel\", \"narration\": \"Opening.\"}")))).errors,
                                 QStringLiteral("doesn't name it")));
        QVERIFY(anyErrorContains(Tutorials::parse(lessonJson(step({}, QStringLiteral("{\"action\": \"split\"}")))).errors,
                                 QStringLiteral("nothing to say")));
        QVERIFY(anyErrorContains(
            Tutorials::parse(lessonJson(step(QStringLiteral("settings.ai.keyField"), QStringLiteral("{\"action\": \"panel\", \"argument\": \"x\", \"narration\": \"Typing.\"}")))).errors,
            QStringLiteral("credential control")));

        // In the built-in lessons, no step that points at a credential
        // control has anything but a description.
        for (const Tutorials::Lesson &lesson : Tutorials::builtIn().lessons) {
            for (const Tutorials::Step &item : lesson.steps) {
                if (item.target.startsWith(QLatin1String("settings.ai."))) {
                    QVERIFY2(item.demo.isEmpty() || item.demo.action == QLatin1String("simulate"), qPrintable(lesson.id + u'/' + item.id));
                }
            }
        }
        QVERIFY(Tutorials::demonstrable(*Tutorials::builtIn().lesson(QStringLiteral("sidebar-terminal"))));
        QVERIFY(!Tutorials::demonstrable(*Tutorials::builtIn().lesson(QStringLiteral("connect-ai"))));
    }

    // Show me and Do it for me run only lessons that have demos; Guide is
    // where every lesson ends up again.
    void modesStartOnlyWhereTheyCanAndEndInGuide()
    {
        auto settings = freshSettings(QStringLiteral("modes"));
        TutorialStore store(nullptr, settings.get());
        QSignalSpy modes(&store, &TutorialStore::modeChanged);

        QCOMPARE(store.mode(), QStringLiteral("guide"));
        QVERIFY(!store.startIn(QStringLiteral("connect-ai"), QStringLiteral("demonstrate")));
        QVERIFY(!store.startIn(QStringLiteral("connect-ai"), QStringLiteral("execute")));
        QVERIFY(!store.startIn(QStringLiteral("sidebar-terminal"), QStringLiteral("teleport")));
        QVERIFY(!store.active());
        QVERIFY(!store.setMode(QStringLiteral("demonstrate")));

        QVERIFY(store.startIn(QStringLiteral("sidebar-terminal"), QStringLiteral("demonstrate")));
        QCOMPARE(store.mode(), QStringLiteral("demonstrate"));
        store.next();
        QVERIFY(store.setMode(QStringLiteral("execute")));
        QCOMPARE(store.mode(), QStringLiteral("execute"));
        QCOMPARE(store.stepIndex(), 1);

        // Ending in any way returns to Guide; so does starting another lesson.
        store.pause();
        QCOMPARE(store.mode(), QStringLiteral("guide"));
        QVERIFY(store.resume());
        QCOMPARE(store.mode(), QStringLiteral("guide"));
        QCOMPARE(store.stepIndex(), 1);
        QVERIFY(store.startIn(QStringLiteral("sidebar-terminal"), QStringLiteral("demonstrate")));
        QVERIFY(store.start(QStringLiteral("connect-ai")));
        QCOMPARE(store.mode(), QStringLiteral("guide"));
        QVERIFY(!store.setMode(QStringLiteral("demonstrate")));
        store.exit();
        QCOMPARE(store.mode(), QStringLiteral("guide"));
        QVERIFY(modes.count() >= 4);
    }

    void searchFindsLessonsByWhatPeopleSay()
    {
        const Tutorials::Catalog &catalog = Tutorials::builtIn();
        const auto ids = [&](const QString &query) {
            QStringList out;
            for (const Tutorials::Lesson &lesson : Tutorials::search(catalog, query)) {
                out.append(lesson.id);
            }
            return out;
        };
        QCOMPARE(ids(QString()).size(), catalog.lessons.size());
        QVERIFY(ids(QStringLiteral("terminal")).contains(QStringLiteral("sidebar-terminal")));
        QVERIFY(ids(QStringLiteral("API KEY")).contains(QStringLiteral("connect-ai")));
        QVERIFY(ids(QStringLiteral("api key")).contains(QStringLiteral("change-key")));
        // A title match comes first.
        QCOMPARE(ids(QStringLiteral("connect")).value(0), QStringLiteral("connect-ai"));
        // Every word must match.
        QVERIFY(ids(QStringLiteral("terminal openai")).isEmpty());
    }

    // Chat questions in a person's own words find the right lesson.
    void rankingReadsQuestions()
    {
        const Tutorials::Catalog &catalog = Tutorials::builtIn();
        const auto first = [&](const QString &question) {
            const QList<Tutorials::Lesson> found = Tutorials::rank(catalog, question, 3);
            return found.isEmpty() ? QString() : found.first().id;
        };
        QCOMPARE(first(QStringLiteral("How do I open a terminal beside my files?")), QStringLiteral("sidebar-terminal"));
        QCOMPARE(first(QStringLiteral("how can I split the panels")), QStringLiteral("sidebar-terminal"));
        QCOMPARE(first(QStringLiteral("I want to connect to OpenAI")), QStringLiteral("connect-ai"));
        QCOMPARE(first(QStringLiteral("give me a tour")), QStringLiteral("quick-tour"));
        QVERIFY(Tutorials::rank(catalog, QStringLiteral("how do I do it"), 3).isEmpty());
        QVERIFY(Tutorials::rank(catalog, QStringLiteral("bake sourdough"), 3).isEmpty());
        QCOMPARE(Tutorials::rank(catalog, QStringLiteral("split the panels and add a terminal or a layout"), 1).size(), 1);
        QCOMPARE(Tutorials::lessonLink(QStringLiteral("chat")), QStringLiteral("archivist://lesson/chat"));
    }

    // The self-audit's two questions: the right lesson alone, and an honest
    // nothing instead of three unrelated lessons.
    void rankingReturnsOnlyRelevantLessons()
    {
        const Tutorials::Catalog &catalog = Tutorials::builtIn();
        const QList<Tutorials::Ranked> terminal = Tutorials::rankScored(catalog, QStringLiteral("How do I open a terminal beside my work?"), 3);
        QCOMPARE(terminal.size(), 1);
        QCOMPARE(terminal.first().lesson.id, QStringLiteral("sidebar-terminal"));
        QVERIFY(terminal.first().relevance > 0.5);
        QVERIFY(terminal.first().matchedWords.contains(QStringLiteral("terminal")));

        QVERIFY(Tutorials::rankScored(catalog, QStringLiteral("Can I create a custom interactive tutorial and save it for reuse?"), 3).isEmpty());
        // Whole words: "open" is not "OpenAI".
        for (const Tutorials::Ranked &entry : Tutorials::rankScored(catalog, QStringLiteral("open something"), 3)) {
            QVERIFY(entry.lesson.id != QStringLiteral("connect-ai"));
        }
    }


    // ---- Composed lessons: the AI's lessons, proved end to end -------------

    // One request, two apps: with nothing set up, Archivist adds the steps
    // the terminal needs; with the folder open and the workspace showing,
    // the lesson is the one step.
    void aComposedLessonAdaptsToLiveState()
    {
        using namespace Tutorials::Compose;
        const Capabilities::Registry registry = Capabilities::shared();
        Request request;
        request.title = QStringLiteral("Get a terminal");
        request.steps.append({QStringLiteral("workspace.terminal.open"), {}, {}, {}});

        const Result fresh = compose(request, registry, {{QStringLiteral("home-active"), true}});
        QVERIFY2(fresh.ok, qPrintable(fresh.errors.isEmpty() ? QString() : fresh.errors.first().reason));
        QStringList titles;
        for (const Tutorials::Step &step : fresh.lesson.steps) {
            titles.append(step.title);
        }
        QCOMPARE(titles, (QStringList{QStringLiteral("Go to your workspace"), QStringLiteral("Open a folder"), QStringLiteral("Start a terminal")}));
        QCOMPARE(fresh.added.size(), 2);
        QCOMPARE(fresh.added.at(1).toMap().value(QStringLiteral("because")).toString(), QStringLiteral("No project folder is open."));
        // The folder is the person's: shown, never done for them.
        QCOMPARE(fresh.lesson.steps.at(1).demo.action, QStringLiteral("simulate"));
        QCOMPARE(fresh.lesson.steps.at(2).demo.action, QStringLiteral("terminal"));
        QCOMPARE(fresh.lesson.steps.at(2).doneWhen, QStringLiteral("terminal-open"));
        QCOMPARE(fresh.lesson.chapter, QStringLiteral("Your lessons"));

        const Result ready = compose(request, registry, {{QStringLiteral("workspace-active"), true}, {QStringLiteral("folder-open"), true}});
        QVERIFY(ready.ok);
        QCOMPARE(ready.lesson.steps.size(), 1);
        QVERIFY(ready.added.isEmpty());
        QVERIFY(ready.alreadyDone.isEmpty());

        const Result done = compose(request, registry, {{QStringLiteral("workspace-active"), true}, {QStringLiteral("folder-open"), true},
                                                        {QStringLiteral("terminal-open"), true}});
        QCOMPARE(done.alreadyDone.size(), 1);
        // Same request, same id, so a link stays valid.
        QCOMPARE(fresh.lesson.id, lessonIdFor(request));
    }

    // Deterministic refusals: nothing invented, nothing half-built.
    void composingRefusesWhatIsNotRegistered()
    {
        using namespace Tutorials::Compose;
        const Capabilities::Registry registry = Capabilities::shared();
        Request request;
        request.title = QStringLiteral("Mixed");
        request.steps.append({QStringLiteral("workspace.split_bottom"), {}, {}, {}});
        request.steps.append({QStringLiteral("shell.panel.open"), {{QStringLiteral("panel"), QStringLiteral("navigation.nowhere")}}, {}, {}});
        request.steps.append({QStringLiteral("workspace.panels.split"), {}, QString(60, QLatin1Char('x')), {}});
        const Result result = compose(request, registry, {});
        QVERIFY(!result.ok);
        QCOMPARE(result.errors.size(), 3);
        QCOMPARE(result.errors.at(0).step, 1);
        QVERIFY(result.errors.at(0).alternatives.contains(QStringLiteral("workspace.panels.split")));
        QVERIFY(result.errors.at(1).reason.contains(QStringLiteral("must be one of")));
        QVERIFY(result.errors.at(2).reason.contains(QStringLiteral("longer than")));
        QVERIFY(result.lesson.id.isEmpty());

        // A parameter fills the target and the demo.
        Request panel;
        panel.title = QStringLiteral("Your files");
        panel.steps.append({QStringLiteral("shell.panel.open"), {{QStringLiteral("panel"), QStringLiteral("navigation.navigator")}}, {}, {}});
        const Result bound = compose(panel, registry, {{QStringLiteral("workspace-active"), true}});
        QVERIFY(bound.ok);
        QCOMPARE(bound.lesson.steps.first().target, QStringLiteral("rail.navigation.navigator"));
        QCOMPARE(bound.lesson.steps.first().demo.argument, QStringLiteral("navigation.navigator"));
    }

    // A composed lesson runs in the same runner as a built-in one, reports
    // its session, and is temporary until the person saves it.
    void aComposedLessonRunsReportsItsSessionAndCanBeSaved()
    {
        Tutorials::Composed::clear();
        Tutorials::Session::clear();
        auto settings = freshSettings(QStringLiteral("composed"));
        Tutorials::Compose::Request request;
        request.title = QStringLiteral("Code review workspace");
        request.steps.append({QStringLiteral("workspace.panels.split"), {}, QStringLiteral("Make room"), {}});
        request.steps.append({QStringLiteral("workspace.terminal.open"), {}, {}, {}});
        const auto result = Tutorials::Compose::compose(request, Capabilities::shared(),
                                                        {{QStringLiteral("workspace-active"), true}, {QStringLiteral("folder-open"), true}});
        QVERIFY(result.ok);
        Tutorials::Composed::add(result.lesson, false);
        const QString id = result.lesson.id;

        {
            TutorialStore store(nullptr, settings.get());
            QCOMPARE(store.lesson(id).value(QStringLiteral("id")).toString(), id);
            QVERIFY(store.isTemporary(id));
            QVERIFY(store.start(id));
            QVERIFY(store.lessonTemporary());
            QCOMPARE(store.stepCount(), 2);

            QVariantMap session = Tutorials::Session::current();
            QCOMPARE(session.value(QStringLiteral("status")).toString(), QStringLiteral("active"));
            QCOMPARE(session.value(QStringLiteral("currentStep")).toInt(), 1);
            QCOMPARE(session.value(QStringLiteral("waitingFor")).toString(), QStringLiteral("panels-split"));
            store.reportStepStatus(QStringLiteral("control-missing"), QStringLiteral("Split right isn't on screen."));
            session = Tutorials::Session::current();
            QVERIFY(session.value(QStringLiteral("blocked")).toBool());
            QCOMPARE(session.value(QStringLiteral("reason")).toString(), QStringLiteral("Split right isn't on screen."));

            // Do it for me from a link only asks first.
            QSignalSpy asked(&store, &TutorialStore::executeConfirmationRequested);
            QVERIFY(store.startToExecute(id));
            QCOMPARE(asked.count(), 1);
            QCOMPARE(store.mode(), QStringLiteral("guide"));

            QVERIFY(store.saveLesson(id));
            QVERIFY(!store.isTemporary(id));
            QVERIFY(!store.saveLesson(id));
            store.next();
            store.next();
            QVERIFY(!store.active());
            QVERIFY(store.completed().contains(id));
            session = Tutorials::Session::current();
            QCOMPARE(session.value(QStringLiteral("status")).toString(), QStringLiteral("idle"));
            QCOMPARE(session.value(QStringLiteral("lastOutcome")).toString(), QStringLiteral("finished"));
        }

        // A new run of the app: the saved lesson comes back, in Help's
        // search too; a temporary one wouldn't.
        Tutorials::Composed::clear();
        {
            TutorialStore store(nullptr, settings.get());
            QCOMPARE(store.lesson(id).value(QStringLiteral("title")).toString(), QStringLiteral("Code review workspace"));
            QVERIFY(!store.isTemporary(id));
            bool listed = false;
            for (const QVariant &row : store.search(QStringLiteral("review"))) {
                listed = listed || row.toMap().value(QStringLiteral("id")).toString() == id;
            }
            QVERIFY(listed);
            QVERIFY(store.forgetLesson(id));
            QVERIFY(store.lesson(id).isEmpty());
        }
        Tutorials::Composed::clear();
        {
            TutorialStore store(nullptr, settings.get());
            QVERIFY(store.lesson(id).isEmpty());
        }
    }

    void aLessonRunsForwardAndBackAndIsRecorded()
    {
        auto settings = freshSettings(QStringLiteral("run"));
        TutorialStore store(nullptr, settings.get());
        QSignalSpy finished(&store, &TutorialStore::lessonFinished);

        QVERIFY(!store.start(QStringLiteral("no-such-lesson")));
        QVERIFY(!store.active());

        QVERIFY(store.start(QStringLiteral("sidebar-terminal")));
        QVERIFY(store.active());
        QCOMPARE(store.stepIndex(), 0);
        QCOMPARE(store.stepCount(), 6);
        QVERIFY(store.enteredForward());
        QCOMPARE(store.step().value(QStringLiteral("doneWhen")).toString(), QStringLiteral("folder-open"));

        store.next();
        store.next();
        QCOMPARE(store.stepIndex(), 2);
        store.back();
        QCOMPARE(store.stepIndex(), 1);
        // Back doesn't let the overlay skip the step again.
        QVERIFY(!store.enteredForward());
        store.back();
        store.back();
        QCOMPARE(store.stepIndex(), 0);

        for (int i = 0; i < 6; ++i) {
            store.next();
        }
        QVERIFY(!store.active());
        QCOMPARE(finished.count(), 1);
        QCOMPARE(store.completed(), QStringList{QStringLiteral("sidebar-terminal")});
        QVERIFY(store.search(QStringLiteral("terminal")).value(0).toMap().value(QStringLiteral("completed")).toBool());

        // Kept per profile.
        TutorialStore again(nullptr, settings.get());
        QCOMPARE(again.completed(), QStringList{QStringLiteral("sidebar-terminal")});
        again.resetProgress();
        QVERIFY(again.completed().isEmpty());
    }

    void exitRecordsNothingAndPauseResumesWhereItStopped()
    {
        auto settings = freshSettings(QStringLiteral("pause"));
        TutorialStore store(nullptr, settings.get());

        store.start(QStringLiteral("connect-ai"));
        store.next();
        store.exit();
        QVERIFY(!store.active());
        QVERIFY(store.completed().isEmpty());
        QVERIFY(store.resumeLessonId().isEmpty());

        store.start(QStringLiteral("connect-ai"));
        store.next();
        store.next();
        store.pause();
        QVERIFY(!store.active());
        QCOMPARE(store.resumeLessonId(), QStringLiteral("connect-ai"));
        QCOMPARE(store.resumeLessonTitle(), QStringLiteral("Connect AI"));

        TutorialStore later(nullptr, settings.get());
        QVERIFY(later.resume());
        QCOMPARE(later.lessonId(), QStringLiteral("connect-ai"));
        QCOMPARE(later.stepIndex(), 2);
        QVERIFY(later.resumeLessonId().isEmpty());
    }

    // Targets are pointers only; a destroyed control drops out on its own.
    void targetsComeAndGo()
    {
        auto settings = freshSettings(QStringLiteral("targets"));
        TutorialStore store(nullptr, settings.get());
        QSignalSpy changed(&store, &TutorialStore::targetsChanged);

        auto first = std::make_unique<QObject>();
        auto second = std::make_unique<QObject>();
        store.registerTarget(QStringLiteral("dock.split"), first.get());
        store.registerTarget(QStringLiteral("dock.split"), first.get());
        store.registerTarget(QStringLiteral("dock.split"), second.get());
        QCOMPARE(store.targets(QStringLiteral("dock.split")).size(), 2);
        QCOMPARE(store.targetIds(), QStringList{QStringLiteral("dock.split")});

        first.reset();
        QCOMPARE(store.targets(QStringLiteral("dock.split")).size(), 1);
        store.unregisterTarget(QStringLiteral("dock.split"), second.get());
        QVERIFY(store.targets(QStringLiteral("dock.split")).isEmpty());
        QVERIFY(store.targetIds().isEmpty());
        QVERIFY(changed.count() >= 3);

        store.registerTarget(QString(), second.get());
        store.registerTarget(QStringLiteral("x"), nullptr);
        QVERIFY(store.targetIds().isEmpty());
    }

    void flagsReportSurfacesWithoutTheirOwnStore()
    {
        auto settings = freshSettings(QStringLiteral("flags"));
        TutorialStore store(nullptr, settings.get());
        QSignalSpy changed(&store, &TutorialStore::flagsChanged);
        store.setFlag(QStringLiteral("settings-open"), true);
        store.setFlag(QStringLiteral("settings-open"), true);
        QVERIFY(store.flag(QStringLiteral("settings-open")));
        QCOMPARE(changed.count(), 1);
        store.setFlag(QStringLiteral("settings-open"), false);
        QVERIFY(!store.flag(QStringLiteral("settings-open")));
        QVERIFY(store.flags().isEmpty());
    }
};

QTEST_GUILESS_MAIN(CoreTutorialsTest)
#include "core_tutorials_test.moc"
