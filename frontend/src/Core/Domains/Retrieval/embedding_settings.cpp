#include "embedding_settings.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QRegularExpression>
#include <QUrl>

namespace
{
QMutex &settingsMutex()
{
    static QMutex mutex;
    return mutex;
}

Retrieval::EmbeddingSettings::Settings &appliedSettings()
{
    static Retrieval::EmbeddingSettings::Settings settings;
    return settings;
}

QVariantMap profileSettings(CoreDatabase &database)
{
    const auto row = database.prepare(QStringLiteral("SELECT settings_json FROM user_profile WHERE id = 1")).one();
    if (!row) {
        return {};
    }
    return QJsonDocument::fromJson(row->value(QStringLiteral("settings_json")).toString().toUtf8()).object().toVariantMap();
}

Retrieval::EmbeddingSettings::Settings fromVariant(const QVariantMap &map)
{
    Retrieval::EmbeddingSettings::Settings settings;
    if (map.value(QStringLiteral("provider")).toString() == Retrieval::localEmbeddingProvider) {
        settings.provider = Retrieval::localEmbeddingProvider;
    }
    settings.localUrl = map.value(QStringLiteral("localUrl")).toString().trimmed();
    settings.model = map.value(QStringLiteral("model")).toString().trimmed();
    settings.dimensions = map.value(QStringLiteral("dimensions")).toInt();
    return settings;
}
}

namespace Retrieval
{
namespace EmbeddingSettings
{
QVariantMap Settings::toVariant() const
{
    return {{QStringLiteral("provider"), provider},
            {QStringLiteral("localUrl"), localUrl},
            {QStringLiteral("model"), model},
            {QStringLiteral("dimensions"), dimensions}};
}

Settings load(CoreDatabase &database)
{
    return fromVariant(profileSettings(database).value(QStringLiteral("embedding")).toMap());
}

QVariantMap save(CoreDatabase &database, const QVariantMap &input)
{
    const auto fail = [](const QString &message) { return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}}; };
    const QString provider = input.value(QStringLiteral("provider")).toString();
    if (provider != QStringLiteral("openai") && provider != localEmbeddingProvider) {
        return fail(QStringLiteral("Choose OpenAI or a model server."));
    }
    Settings settings = fromVariant(input);
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z0-9._:/@+-]{0,120}$"));
    if (!identifier.match(settings.model).hasMatch()) {
        return fail(QStringLiteral("A model name has letters, digits and . _ : / @ + - only."));
    }
    if (settings.dimensions < 0 || settings.dimensions > 8192) {
        return fail(QStringLiteral("Vector size is between 1 and 8192, or empty for the model's own."));
    }
    if (settings.provider == QStringLiteral("openai")) {
        settings.localUrl.clear();
    } else if (!settings.localUrl.isEmpty()) {
        const QUrl url(settings.localUrl);
        if (!url.isValid() || (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https")) || url.host().isEmpty()) {
            return fail(QStringLiteral("The server address is a URL such as http://127.0.0.1:11434/v1."));
        }
    }
    QVariantMap values = profileSettings(database);
    values.insert(QStringLiteral("embedding"), settings.toVariant());
    const QString json = QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(values)).toJson(QJsonDocument::Compact));
    database.prepare(QStringLiteral("INSERT INTO user_profile (id, settings_json) VALUES (1, ?1) ON CONFLICT(id) DO UPDATE SET settings_json = ?1"))
        .bind(1, json)
        .run();
    const EmbeddingConfig next = configFor(settings);
    const EmbeddingConfig running = currentEmbeddingConfig();
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("settings"), settings.toVariant()},
            {QStringLiteral("restartNeeded"), !(next == running) || next.destination != running.destination || !(settings == applied())},
            {QStringLiteral("model"), next.model},
            {QStringLiteral("destination"), next.destination}};
}

void apply(const Settings &settings)
{
    QMutexLocker lock(&settingsMutex());
    appliedSettings() = settings;
}

Settings applied()
{
    QMutexLocker lock(&settingsMutex());
    return appliedSettings();
}

bool environmentOverrides()
{
    return !qEnvironmentVariable("ARCHIVIST_EMBEDDING_PROVIDER").trimmed().isEmpty() || !qEnvironmentVariable("ARCHIVIST_EMBEDDING_MODEL").trimmed().isEmpty()
        || !qEnvironmentVariable("ARCHIVIST_EMBEDDING_DIMENSIONS").trimmed().isEmpty();
}

EmbeddingConfig configFor(const Settings &settings)
{
    EmbeddingConfig config;
    config.destination = destinationFor(QStringLiteral("openai"), qEnvironmentVariable("OPENAI_BASE_URL"));
    if (settings.provider == localEmbeddingProvider) {
        config.provider = localEmbeddingProvider;
        config.model = QStringLiteral("nomic-embed-text-v1.5");
        config.dimensions = 768;
        // Local models take a few thousand tokens at most.
        config.maxInputCharacters = 6000;
        // The local model server runs on this computer unless pointed elsewhere.
        config.destination = destinationFor(localEmbeddingProvider, settings.localUrl);
    }
    if (!settings.model.isEmpty()) {
        config.model = settings.model;
    }
    if (settings.dimensions > 0 && settings.dimensions <= 8192) {
        config.dimensions = settings.dimensions;
    }
    applyPreprocessing(config);
    return config;
}
}

EmbeddingConfig currentEmbeddingConfig()
{
    if (!EmbeddingSettings::environmentOverrides()) {
        return EmbeddingSettings::configFor(EmbeddingSettings::applied());
    }
    EmbeddingSettings::Settings settings;
    settings.provider = qEnvironmentVariable("ARCHIVIST_EMBEDDING_PROVIDER").trimmed().toLower() == localEmbeddingProvider ? localEmbeddingProvider : QStringLiteral("openai");
    settings.localUrl = qEnvironmentVariable("ARCHIVIST_LOCAL_EMBEDDING_URL").trimmed();
    settings.model = qEnvironmentVariable("ARCHIVIST_EMBEDDING_MODEL").trimmed();
    bool ok = false;
    const int dimensions = qEnvironmentVariableIntValue("ARCHIVIST_EMBEDDING_DIMENSIONS", &ok);
    settings.dimensions = ok ? dimensions : 0;
    return EmbeddingSettings::configFor(settings);
}

QString localEmbeddingUrl()
{
    const QString url = qEnvironmentVariable("ARCHIVIST_LOCAL_EMBEDDING_URL").trimmed();
    if (!url.isEmpty() || EmbeddingSettings::environmentOverrides()) {
        return url;
    }
    return EmbeddingSettings::applied().localUrl;
}
}
