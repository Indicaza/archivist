#pragma once

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <memory>
#include <utility>

// Carries a job's result from a worker back to the thread its context (the
// object that asked) lives on.
//
// The context may be destroyed on that thread at any moment, so a worker
// must never touch it: checking a QPointer there and then posting to the
// object is a race. The worker posts to a target that the route itself keeps
// alive, and the context is checked on its own thread, where it can't
// disappear in between.
class CallbackRoute
{
public:
    // Create on the caller's thread, while `context` is known to be alive.
    // Without a context there is nobody to call: the route is empty.
    static CallbackRoute to(QObject *context)
    {
        CallbackRoute route;
        if (context) {
            // Deleted by whoever lets go last, on that thread. That is safe
            // here: a queued call holds the route, so nothing is queued or
            // running for the target by then, and it has no children, timers
            // or connections. Not deleteLater(): the last route can go while
            // the process exits, and on Windows it then never finished.
            route.m_target = std::make_shared<QObject>();
            route.m_target->moveToThread(context->thread());
            route.m_context = context;
        }
        return route;
    }

    [[nodiscard]] explicit operator bool() const { return m_target != nullptr; }

    // From any thread: queues one call on the context's thread, `alive` if
    // the context still exists then and `gone` if it doesn't.
    template<typename Alive, typename Gone>
    void post(Alive alive, Gone gone) const
    {
        if (!m_target) {
            return;
        }
        QMetaObject::invokeMethod(
            m_target.get(),
            [route = *this, alive = std::move(alive), gone = std::move(gone)]() {
                if (route.m_context) {
                    alive();
                } else {
                    gone();
                }
            },
            Qt::QueuedConnection
        );
    }

private:
    std::shared_ptr<QObject> m_target;
    QPointer<QObject> m_context; // read only on the context's thread
};
