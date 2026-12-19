// The capability registry: the built-in registry is valid and matches what
// lessons use, validation refuses what would let Archivist act where only a
// person may, plugins register through the same rules, parameters bind
// only to allowed values, and live state reported by the app reaches code
// on other threads.

#include "App/Domains/Capabilities/capability_store.h"
#include "Core/Domains/Capabilities/capability_registry.h"
#include "Core/Domains/Tutorials/tutorial_catalog.h"

#include <QSignalSpy>
#include <QtTest>

#include <thread>

namespace
{
bool anyErrorContains(const QStringList &errors, const QString &text)
{
    for (const QString &error : errors) {
        if (error.contains(text)) {
            return true;
        }
    }
    return false;
}

QByteArray registryJson(const QString &actionJson)
{
    return QStringLiteral(R"({
        "states": [{"id": "ready", "summary": "Ready.", "unmet": "Not ready."}],
        "capabilities": [{"id": "cap", "title": "Cap", "actions": [%1]}]
    })").arg(actionJson).toUtf8();
}

const QString goodAction = QStringLiteral(
    R"({"id": "cap.do", "title": "Do", "instruction": "Click Do.", "permission": "person", "reversibility": "undoable", "sideEffects": "None."})");
} // namespace

class CoreCapabilitiesTest final : public QObject
{
    Q_OBJECT

private slots:
    void cleanup()
    {
        Capabilities::LiveState::clear();
    }

    void theBuiltInRegistryIsValid()
    {
        const Capabilities::Registry registry = Capabilities::shared();
        QVERIFY2(registry.errors.isEmpty(), qPrintable(registry.errors.join(QLatin1Char('\n'))));
        QVERIFY(registry.action(QStringLiteral("workspace.panels.split")));
        QVERIFY(registry.action(QStringLiteral("workspace.terminal.open")));
        QVERIFY(registry.state(QStringLiteral("folder-open")));
    }

    // One source of truth: lessons wait on the registry's states, use its
    // operations, and teach its capabilities.
    void lessonsReadTheRegistry()
    {
        const Capabilities::Registry registry = Capabilities::shared();
        QCOMPARE(Tutorials::conditionIds(), QStringList{QStringLiteral("always")} + registry.stateIds());
        for (const QString &operation : Capabilities::operations()) {
            QVERIFY(Tutorials::demoActions().contains(operation));
        }
        const Tutorials::Catalog &catalog = Tutorials::builtIn();
        QVERIFY2(catalog.errors.isEmpty(), qPrintable(catalog.errors.join(QLatin1Char('\n'))));
        for (const Tutorials::Capability &capability : catalog.capabilities) {
            QVERIFY2(registry.capability(capability.id), qPrintable(capability.id));
        }
        for (const Tutorials::Lesson &lesson : catalog.lessons) {
            for (const QString &capability : lesson.capabilities) {
                QVERIFY2(registry.capability(capability), qPrintable(lesson.id + QStringLiteral(": ") + capability));
            }
        }
    }

    void validationRefusesUnsafeOrUnclearActions()
    {
        QVERIFY(Capabilities::parse(registryJson(goodAction)).errors.isEmpty());
        const auto errorsFor = [](const QString &action) { return Capabilities::parse(registryJson(action)).errors; };

        QVERIFY(anyErrorContains(errorsFor(QStringLiteral(
            R"({"id": "cap.do", "title": "Do", "instruction": "x", "requires": ["moon"], "permission": "person", "reversibility": "undoable", "sideEffects": "x"})")),
            QStringLiteral("unknown state \"moon\"")));
        // Only Archivist's own actions have an operation.
        QVERIFY(anyErrorContains(errorsFor(QStringLiteral(
            R"({"id": "cap.do", "title": "Do", "instruction": "x", "operation": "split", "narration": "n", "permission": "person", "reversibility": "undoable", "sideEffects": "x"})")),
            QStringLiteral("person's to do")));
        QVERIFY(anyErrorContains(errorsFor(QStringLiteral(
            R"({"id": "cap.do", "title": "Do", "instruction": "x", "operation": "launch", "narration": "n", "permission": "arrange", "reversibility": "undoable", "sideEffects": "x"})")),
            QStringLiteral("unknown operation")));
        // A credential field is always the person's.
        QVERIFY(anyErrorContains(errorsFor(QStringLiteral(
            R"({"id": "cap.do", "title": "Do", "instruction": "x", "target": "settings.ai.keyField", "fallback": "f", "permission": "arrange", "reversibility": "undoable", "sideEffects": "x"})")),
            QStringLiteral("credential")));
        // Every action says what it changes.
        QVERIFY(anyErrorContains(errorsFor(QStringLiteral(
            R"({"id": "cap.do", "title": "Do", "instruction": "x", "permission": "person", "reversibility": "undoable"})")),
            QStringLiteral("sideEffects")));
        QVERIFY(anyErrorContains(errorsFor(QStringLiteral(
            R"({"id": "cap.do", "title": "Do", "instruction": "x", "target": "rail.{panel}", "fallback": "f", "permission": "person", "reversibility": "undoable", "sideEffects": "x"})")),
            QStringLiteral("{panel}")));
    }

    void demonstrateAndExecuteFollowPermissionAndReversibility()
    {
        const Capabilities::Registry registry = Capabilities::shared();
        QVERIFY(registry.action(QStringLiteral("workspace.panels.split"))->demonstrable());
        // A terminal stays open, so it can be done for the person but not
        // demonstrated and put back.
        QVERIFY(registry.action(QStringLiteral("workspace.terminal.open"))->performable());
        QVERIFY(!registry.action(QStringLiteral("workspace.terminal.open"))->demonstrable());
        QVERIFY(!registry.action(QStringLiteral("ai.key.enter"))->performable());
        QVERIFY(!registry.action(QStringLiteral("project.folder.open"))->performable());
    }

    // A component or plugin registers through the same validation.
    void pluginsRegisterUnderTheSameRules()
    {
        Capabilities::Capability plugin;
        plugin.id = QStringLiteral("example.plugin");
        plugin.title = QStringLiteral("Example");
        plugin.owner = QStringLiteral("example");
        Capabilities::Action action;
        action.id = QStringLiteral("example.plugin.open");
        action.title = QStringLiteral("Open the example");
        action.instruction = QStringLiteral("Click Example.");
        action.permission = QStringLiteral("person");
        action.reversibility = QStringLiteral("undoable");
        action.sideEffects = QStringLiteral("Opens a panel.");
        action.preconditions = {QStringLiteral("workspace-active")};
        plugin.actions.append(action);

        QString error;
        QVERIFY2(Capabilities::registerCapability(plugin, &error), qPrintable(error));
        QVERIFY(Capabilities::shared().action(QStringLiteral("example.plugin.open")));
        QCOMPARE(Capabilities::shared().action(QStringLiteral("example.plugin.open"))->capabilityId, plugin.id);
        QVERIFY(!Capabilities::registerCapability(plugin, &error));
        QVERIFY(error.contains(QStringLiteral("already")));

        Capabilities::Capability unsafe = plugin;
        unsafe.id = QStringLiteral("example.unsafe");
        unsafe.actions.first().id = QStringLiteral("example.unsafe.run");
        unsafe.actions.first().operation = QStringLiteral("rm -rf");
        QVERIFY(!Capabilities::registerCapability(unsafe, &error));
        QVERIFY(!Capabilities::shared().capability(QStringLiteral("example.unsafe")));
    }

    void parametersBindOnlyToAllowedValues()
    {
        const Capabilities::Registry registry = Capabilities::shared();
        const Capabilities::Action *open = registry.action(QStringLiteral("shell.panel.open"));
        QVERIFY(open);
        // The panel list comes from the rail itself.
        QVERIFY(Capabilities::allowedValues(open->parameters.first()).contains(QStringLiteral("navigation.navigator")));
        QString error;
        const auto bound = Capabilities::bind(*open, {{QStringLiteral("panel"), QStringLiteral("navigation.navigator")}}, &error);
        QVERIFY2(bound, qPrintable(error));
        QCOMPARE(bound->target, QStringLiteral("rail.navigation.navigator"));
        QCOMPARE(bound->argument, QStringLiteral("navigation.navigator"));
        QVERIFY(!Capabilities::bind(*open, {{QStringLiteral("panel"), QStringLiteral("navigation.nowhere")}}, &error));
        QVERIFY(!Capabilities::bind(*open, {}, &error));
        QVERIFY(!Capabilities::bind(*open, {{QStringLiteral("panel"), QStringLiteral("navigation.navigator")}, {QStringLiteral("extra"), 1}}, &error));
    }

    // The app reports state on the UI thread; another thread reads it.
    void liveStateReachesOtherThreads()
    {
        QVERIFY(!Capabilities::LiveState::reported());
        CapabilityStore store;
        QSignalSpy changed(&store, &CapabilityStore::statesChanged);
        store.reportState({{QStringLiteral("folder-open"), true}, {QStringLiteral("not-a-state"), true}});
        QCOMPARE(changed.count(), 1);
        QVERIFY(store.holds(QStringLiteral("folder-open")));
        QVERIFY(!store.holds(QStringLiteral("not-a-state")));
        QCOMPARE(store.unmetReason(QStringLiteral("terminal-open")), QStringLiteral("No terminal is open."));
        store.reportState({{QStringLiteral("folder-open"), true}});
        QCOMPARE(changed.count(), 1);

        QHash<QString, bool> seen;
        std::thread reader([&seen] { seen = Capabilities::LiveState::snapshot(); });
        reader.join();
        QVERIFY(seen.value(QStringLiteral("folder-open")));
        QVERIFY(!seen.value(QStringLiteral("terminal-open"), true));

        const Capabilities::Registry registry = Capabilities::shared();
        const Capabilities::Action *terminal = registry.action(QStringLiteral("workspace.terminal.open"));
        QCOMPARE(Capabilities::unmetRequirements(*terminal, seen), QStringList{QStringLiteral("workspace-active")});
    }
};

QTEST_GUILESS_MAIN(CoreCapabilitiesTest)
#include "core_capabilities_test.moc"
