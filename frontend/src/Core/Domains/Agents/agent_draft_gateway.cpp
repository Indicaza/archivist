#include "agent_draft_gateway.h"

#include <QMutex>
#include <QMutexLocker>

namespace
{
QMutex &mutex()
{
    static QMutex instance;
    return instance;
}

AgentDrafts::Gateway::Handler &handler()
{
    static AgentDrafts::Gateway::Handler instance;
    return instance;
}
}

namespace AgentDrafts::Gateway
{
void install(Handler next)
{
    QMutexLocker lock(&mutex());
    handler() = std::move(next);
}

bool installed()
{
    QMutexLocker lock(&mutex());
    return bool(handler());
}

QVariantMap call(const QVariantMap &request)
{
    Handler current;
    {
        QMutexLocker lock(&mutex());
        current = handler();
    }
    if (!current) {
        return {
            {QStringLiteral("ok"), false},
            {QStringLiteral("code"), QStringLiteral("UNAVAILABLE")},
            {QStringLiteral("message"), QStringLiteral("The Agent editor isn't open here.")},
        };
    }
    return current(request);
}
}
