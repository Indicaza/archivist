#include "guarded_application.h"

#include <QDebug>
#include <QEvent>
#include <QThread>
#include <exception>

std::atomic<int> GuardedApplication::s_caught{0};

GuardedApplication::GuardedApplication(int &argc, char **argv)
    : QGuiApplication(argc, argv)
{
}

bool GuardedApplication::notify(QObject *receiver, QEvent *event)
{
    try {
        return QGuiApplication::notify(receiver, event);
    } catch (const std::exception &error) {
        ++s_caught;
        qCritical().noquote() << "[Crash guard] An exception escaped an event handler and was dropped:" << error.what()
                              << "· receiver" << (receiver ? receiver->metaObject()->className() : "none")
                              << "· event" << (event ? int(event->type()) : -1)
                              << "· thread" << (QThread::currentThread() ? QThread::currentThread()->objectName() : QString());
    } catch (...) {
        ++s_caught;
        qCritical().noquote() << "[Crash guard] An unknown exception escaped an event handler and was dropped"
                              << "· receiver" << (receiver ? receiver->metaObject()->className() : "none");
    }

    return false;
}

int GuardedApplication::caughtExceptions()
{
    return s_caught.load();
}
