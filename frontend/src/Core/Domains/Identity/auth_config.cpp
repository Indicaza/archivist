#include "Core/Domains/Identity/auth_config.h"

#include <QtEnvironmentVariables>

#ifndef ARCHIVIST_AUTH0_DOMAIN
#define ARCHIVIST_AUTH0_DOMAIN ""
#endif
#ifndef ARCHIVIST_AUTH0_CLIENT_ID
#define ARCHIVIST_AUTH0_CLIENT_ID ""
#endif
#ifndef ARCHIVIST_AUTH0_DEV_DOMAIN
#define ARCHIVIST_AUTH0_DEV_DOMAIN ""
#endif
#ifndef ARCHIVIST_AUTH0_DEV_CLIENT_ID
#define ARCHIVIST_AUTH0_DEV_CLIENT_ID ""
#endif

namespace
{
bool loopbackHost(const QString &host)
{
    return host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost");
}
} // namespace

QUrl AuthConfig::issuer() const
{
    const QString host = domain.section(QLatin1Char(':'), 0, 0);
    return QUrl((loopbackHost(host) ? QStringLiteral("http://") : QStringLiteral("https://")) + domain + QLatin1Char('/'));
}

QUrl AuthConfig::endpoint(const QString &path) const
{
    return issuer().resolved(QUrl(path.startsWith(QLatin1Char('/')) ? path.mid(1) : path));
}

QString AuthConfig::managementAudience() const
{
    return issuer().toString() + QStringLiteral("api/v2/");
}

AuthConfig AuthConfig::current()
{
    AuthConfig config;
#ifdef ARCHIVIST_DEV_TOOLS
    config.environment = QStringLiteral("development");
    config.domain = QStringLiteral(ARCHIVIST_AUTH0_DEV_DOMAIN);
    config.clientId = QStringLiteral(ARCHIVIST_AUTH0_DEV_CLIENT_ID);
    const QString domain = qEnvironmentVariable("ARCHIVIST_AUTH0_DOMAIN").trimmed();
    const QString clientId = qEnvironmentVariable("ARCHIVIST_AUTH0_CLIENT_ID").trimmed();
    if (!domain.isEmpty() && !clientId.isEmpty()) {
        config.domain = domain;
        config.clientId = clientId;
    }
#else
    config.environment = QStringLiteral("production");
    config.domain = QStringLiteral(ARCHIVIST_AUTH0_DOMAIN);
    config.clientId = QStringLiteral(ARCHIVIST_AUTH0_CLIENT_ID);
#endif
    // A pasted "https://tenant/" still means the domain.
    config.domain.remove(QStringLiteral("https://"));
    while (config.domain.endsWith(QLatin1Char('/'))) {
        config.domain.chop(1);
    }
    return config;
}
