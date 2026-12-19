// The welcome flow's rules and memory (onboarding milestone 1). Uses a
// settings file in a temporary folder, never the person's own settings.

#include "App/Domains/Onboarding/onboarding_store.h"
#include "Core/Domains/Onboarding/onboarding.h"

#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

class CoreOnboardingTest final : public QObject
{
    Q_OBJECT

    QTemporaryDir m_directory;

    std::unique_ptr<QSettings> freshSettings(const QString &name)
    {
        return std::make_unique<QSettings>(m_directory.filePath(name + QStringLiteral(".ini")), QSettings::IniFormat);
    }

private slots:
    void suggestionsFollowInterests()
    {
        QCOMPARE(Onboarding::suggestedStartingView({}), QStringLiteral("chat"));
        QCOMPARE(Onboarding::suggestedStartingView({QStringLiteral("exploring")}), QStringLiteral("chat"));
        QCOMPARE(Onboarding::suggestedStartingView({QStringLiteral("writing")}), QStringLiteral("focused"));
        QCOMPARE(Onboarding::suggestedStartingView({QStringLiteral("research"), QStringLiteral("exploring")}), QStringLiteral("focused"));
        QCOMPARE(Onboarding::suggestedStartingView({QStringLiteral("writing"), QStringLiteral("software")}), QStringLiteral("workbench"));
        QCOMPARE(Onboarding::suggestedStartingView({QStringLiteral("nonsense")}), QStringLiteral("chat"));
    }

    // Each starting view maps to a layout that exists, or to none: the
    // welcome flow offers only what works.
    void startingViewsUseRealLayouts()
    {
        const QStringList known{QStringLiteral("development"), QStringLiteral("research")};
        QStringList ids;
        for (const QVariant &value : Onboarding::startingViews()) {
            const QVariantMap view = value.toMap();
            ids.append(view.value(QStringLiteral("id")).toString());
            const QString preset = view.value(QStringLiteral("layoutPresetId")).toString();
            QVERIFY2(preset.isEmpty() || known.contains(preset), qPrintable(preset));
            QVERIFY(!view.value(QStringLiteral("description")).toString().isEmpty());
        }
        QCOMPARE(ids, (QStringList{QStringLiteral("chat"), QStringLiteral("focused"), QStringLiteral("workbench"), QStringLiteral("custom")}));
        // The chat view shows no terminal.
        QVERIFY(!Onboarding::startingViews().first().toMap().value(QStringLiteral("shows")).toStringList().contains(QStringLiteral("terminal")));
        QCOMPARE(Onboarding::layoutPresetFor(QStringLiteral("chat")), QString());
        QCOMPARE(Onboarding::layoutPresetFor(QStringLiteral("custom")), QString());
    }

    void interestsAreNormalized()
    {
        QCOMPARE(Onboarding::normalizedInterests({QStringLiteral("software"), QStringLiteral("x"), QStringLiteral("writing"), QStringLiteral("software")}),
                 (QStringList{QStringLiteral("writing"), QStringLiteral("software")}));
    }

    // Completion and dismissal are remembered per profile, and survive a
    // restart.
    void statusIsRemembered()
    {
        auto settings = freshSettings(QStringLiteral("status"));
        {
            OnboardingStore store(settings.get());
            QCOMPARE(store.status(), QString());
            QVERIFY(!store.finished());
            QSignalSpy changed(&store, &OnboardingStore::changed);
            store.dismiss();
            QCOMPARE(changed.count(), 1);
            QCOMPARE(store.status(), QStringLiteral("dismissed"));
        }
        {
            OnboardingStore reloaded(settings.get());
            QVERIFY(reloaded.finished());
            reloaded.restart();
            QVERIFY(!reloaded.finished());
            reloaded.complete();
            QCOMPARE(reloaded.status(), QStringLiteral("completed"));
        }
        auto other = freshSettings(QStringLiteral("other-profile"));
        QVERIFY(!OnboardingStore(other.get()).finished());
    }

    // A view chosen with no project open waits for the first one, and is
    // applied once.
    void aPendingLayoutIsTakenOnce()
    {
        auto settings = freshSettings(QStringLiteral("pending"));
        OnboardingStore store(settings.get());
        store.setInterests({QStringLiteral("software")});
        QCOMPARE(store.suggestedStartingView(), QStringLiteral("workbench"));
        QCOMPARE(store.chooseStartingView(QStringLiteral("workbench"), true), QStringLiteral("development"));
        QCOMPARE(store.startingView(), QStringLiteral("workbench"));
        QCOMPARE(store.pendingLayoutPreset(), QStringLiteral("development"));
        QCOMPARE(store.takePendingLayoutPreset(), QStringLiteral("development"));
        QCOMPARE(store.takePendingLayoutPreset(), QString());

        // Applied right away (a project is open): nothing waits.
        QCOMPARE(store.chooseStartingView(QStringLiteral("focused"), false), QStringLiteral("research"));
        QCOMPARE(store.pendingLayoutPreset(), QString());
        // Chat and Custom change no layout.
        QCOMPARE(store.chooseStartingView(QStringLiteral("chat"), true), QString());
        QCOMPARE(store.pendingLayoutPreset(), QString());
        QCOMPARE(store.chooseStartingView(QStringLiteral("bogus"), true), QString());
        QCOMPARE(store.startingView(), QStringLiteral("chat"));
    }
};

QTEST_GUILESS_MAIN(CoreOnboardingTest)
#include "core_onboarding_test.moc"
