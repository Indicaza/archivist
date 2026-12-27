// Archivist Forge's window (FORGE.md#the-window).
//
//   archivist-forge [--home <dir>]
//
// For visual checks: FORGE_SCREENSHOT=<file.png> saves the window once it
// has settled and quits; FORGE_PAGE, FORGE_LAYOUT and FORGE_SELECT choose
// what it shows (FORGE.md#screenshots).

#include "App/forge_store.h"

#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>

namespace
{
// A window opened from the Dock or a launcher doesn't get the terminal's
// PATH, so git, node, cmake and ninja can be missing. Adopt the login
// shell's PATH once at startup (macOS and Linux).
void adoptLoginShellPath()
{
#ifndef Q_OS_WIN
    const QString shell = qEnvironmentVariable("SHELL", QStringLiteral("/bin/zsh"));
    QProcess process;
    process.start(shell, {QStringLiteral("-l"), QStringLiteral("-c"), QStringLiteral("printf %s \"$PATH\"")});
    if (process.waitForFinished(4000) && process.exitCode() == 0) {
        const QByteArray path = process.readAllStandardOutput().trimmed();
        if (!path.isEmpty()) {
            const QByteArray current = qgetenv("PATH");
            qputenv("PATH", current.isEmpty() ? path : path + ':' + current);
        }
    }
#endif
}
} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("Archivist Forge"));
    QGuiApplication::setOrganizationName(QStringLiteral("Archivist"));
    QGuiApplication::setApplicationVersion(QStringLiteral(FORGE_VERSION));
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/qt/qml/Forge/assets/forge-icon.svg")));
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    adoptLoginShellPath();

    QString home = Forge::Home::defaultRoot();
    const QStringList args = app.arguments();
    const int homeIndex = args.indexOf(QStringLiteral("--home"));
    if (homeIndex >= 0 && homeIndex + 1 < args.size()) {
        home = args.at(homeIndex + 1);
    }

    ForgeStore store{Forge::Home(home)};
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("forge"), &store);
    engine.rootContext()->setContextProperty(QStringLiteral("forgeVersion"), QStringLiteral(FORGE_VERSION));
    engine.rootContext()->setContextProperty(QStringLiteral("startupPage"), qEnvironmentVariable("FORGE_PAGE"));
    engine.rootContext()->setContextProperty(QStringLiteral("startupLayout"), qEnvironmentVariable("FORGE_LAYOUT"));
    engine.rootContext()->setContextProperty(QStringLiteral("startupSelect"), qEnvironmentVariable("FORGE_SELECT"));
    engine.rootContext()->setContextProperty(QStringLiteral("startupDialog"), qEnvironmentVariable("FORGE_DIALOG"));
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("Forge", "Main");

    const QString screenshot = qEnvironmentVariable("FORGE_SCREENSHOT");
    if (!screenshot.isEmpty() && !engine.rootObjects().isEmpty()) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
        const int delay = qEnvironmentVariableIntValue("FORGE_SCREENSHOT_DELAY") > 0 ? qEnvironmentVariableIntValue("FORGE_SCREENSHOT_DELAY") : 2500;
        QTimer::singleShot(delay, window, [window, screenshot] {
            const bool saved = window->grabWindow().save(screenshot);
            fprintf(stderr, "%s %s\n", saved ? "Saved" : "Couldn't save", qPrintable(screenshot));
            QCoreApplication::exit(saved ? 0 : 1);
        });
    }
    return app.exec();
}
