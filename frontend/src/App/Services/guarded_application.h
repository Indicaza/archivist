#pragma once

#include <QGuiApplication>
#include <atomic>

// The application object. An exception that escapes an event handler on any
// thread (a slot, a queued call, a timer or a network reply) would otherwise
// end the app with SIGABRT. It is logged with the object and event that
// raised it and the event is dropped, so a busy database or a bug in one
// background job can't take the whole workspace down.
//
// This is the last line of defence, not error handling: each caught
// exception is a bug to fix where it was thrown.
class GuardedApplication final : public QGuiApplication
{
public:
    GuardedApplication(int &argc, char **argv);

    bool notify(QObject *receiver, QEvent *event) override;

    // Exceptions caught since start (for tests and diagnostics).
    [[nodiscard]] static int caughtExceptions();

private:
    static std::atomic<int> s_caught;
};
