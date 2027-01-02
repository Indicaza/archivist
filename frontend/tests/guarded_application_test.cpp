#include "App/Services/guarded_application.h"

#include <QObject>
#include <QThread>
#include <QTimer>
#include <QtTest>
#include <stdexcept>

// The crash Zach hit (Dec 31 2026): "database is locked" thrown from a
// background job reached the event loop and the app aborted. With the
// guard, the exception is logged and the app keeps running.
class GuardedApplicationTest final : public QObject
{
    Q_OBJECT

private slots:
    void anExceptionInAQueuedCallOnTheInterfaceThreadIsDropped()
    {
        const int before = GuardedApplication::caughtExceptions();
        bool after = false;
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression(QStringLiteral("Crash guard.*database is locked")));
        QMetaObject::invokeMethod(this, []() { throw std::runtime_error("SQLite exec failed (5): database is locked · BEGIN IMMEDIATE"); }, Qt::QueuedConnection);
        QMetaObject::invokeMethod(this, [&after]() { after = true; }, Qt::QueuedConnection);
        QTRY_VERIFY(after); // the event loop went on to the next event
        QCOMPARE(GuardedApplication::caughtExceptions(), before + 1);
    }

    void anExceptionOnAWorkerThreadIsDropped()
    {
        const int before = GuardedApplication::caughtExceptions();
        QThread thread;
        thread.setObjectName(QStringLiteral("Worker"));
        QObject worker;
        worker.moveToThread(&thread);
        thread.start();
        std::atomic<bool> after{false};
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression(QStringLiteral("Crash guard.*from a timer.*Worker")));
        QMetaObject::invokeMethod(&worker, [&worker]() {
            QTimer::singleShot(0, &worker, []() { throw std::runtime_error("from a timer"); });
        });
        QMetaObject::invokeMethod(&worker, [&after]() { QThread::msleep(50); after = true; });
        QTRY_VERIFY(after.load());
        QTRY_COMPARE(GuardedApplication::caughtExceptions(), before + 1);
        thread.quit();
        thread.wait();
    }
};

int main(int argc, char **argv)
{
    GuardedApplication app(argc, argv);
    GuardedApplicationTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "guarded_application_test.moc"
