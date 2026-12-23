#include "studio_gateway.h"

#include <QMutex>
#include <QMutexLocker>

namespace
{
QMutex &mutex()
{
    static QMutex instance;
    return instance;
}

Studio::Gateway::Handler &handler()
{
    static Studio::Gateway::Handler instance;
    return instance;
}
}

namespace Studio::Gateway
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
            {QStringLiteral("message"), QStringLiteral("The Studio isn't available here.")},
        };
    }
    return current(request);
}
}
