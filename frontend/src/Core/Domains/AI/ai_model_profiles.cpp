#include "ai_model_profiles.h"

#include <QRegularExpression>

namespace AIModelProfiles
{
QVariantMap Profile::toMap() const
{
    return {
        {QStringLiteral("id"), id},
        {QStringLiteral("nativeTools"), nativeTools},
        {QStringLiteral("parallelToolCalls"), parallelToolCalls},
        {QStringLiteral("strictSchemas"), strictSchemas},
        {QStringLiteral("guidance"), guidance},
        {QStringLiteral("examples"), examples},
        {QStringLiteral("maxTools"), maxTools},
        {QStringLiteral("toolBudgetBytes"), toolBudgetBytes},
        {QStringLiteral("resultBudgetChars"), resultBudgetChars},
        {QStringLiteral("maxToolRounds"), maxToolRounds},
        {QStringLiteral("editFormat"), editFormat},
    };
}

QStringList ids()
{
    return {QStringLiteral("frontier"), QStringLiteral("standard"), QStringLiteral("compact")};
}

Profile byId(const QString &id)
{
    Profile profile;
    if (id == QStringLiteral("frontier")) {
        profile.id = id;
        profile.parallelToolCalls = true;
        profile.maxTools = 32;
        profile.toolBudgetBytes = 40000;
        profile.resultBudgetChars = 24000;
        profile.maxToolRounds = 12;
        return profile;
    }
    if (id == QStringLiteral("compact")) {
        profile.id = id;
        // llama.cpp and similar servers accept a schema but don't enforce
        // OpenAI's strict mode; extra keys only cost tokens there.
        profile.strictSchemas = false;
        profile.guidance = true;
        profile.examples = true;
        profile.maxTools = 10;
        profile.toolBudgetBytes = 9000;
        profile.resultBudgetChars = 6000;
        profile.maxToolRounds = 10;
        return profile;
    }
    profile.id = QStringLiteral("standard");
    profile.guidance = true;
    return profile;
}

Profile forModel(const QString &provider, const QString &model, const QString &requested)
{
    if (ids().contains(requested)) {
        return byId(requested);
    }
    const QString fromEnvironment = qEnvironmentVariable("ARCHIVIST_TOOL_PROFILE").trimmed();
    if (ids().contains(fromEnvironment)) {
        return byId(fromEnvironment);
    }
    const QString name = model.toLower();
    if (provider == QStringLiteral("local")) {
        // A local model with tens of billions of parameters behaves like a
        // hosted one; the small ones need the compact presentation.
        static const QRegularExpression large(QStringLiteral("(?:^|[^0-9.])(?:[2-9][0-9]|[1-9][0-9]{2})(?:\\.[0-9]+)?b\\b"));
        return byId(large.match(name).hasMatch() ? QStringLiteral("standard") : QStringLiteral("compact"));
    }
    static const QRegularExpression frontier(QStringLiteral("^(?:gpt-5(?:\\.\\d+)?|gpt-6(?:\\.\\d+)?(?:-[a-z]+)?|o3|o4|claude-(?:opus|sonnet|fable))(?:$|[-.])"));
    static const QRegularExpression small(QStringLiteral("(?:-nano|-mini|haiku)\\b"));
    if (frontier.match(name).hasMatch() && !small.match(name).hasMatch()) {
        return byId(QStringLiteral("frontier"));
    }
    return byId(QStringLiteral("standard"));
}
}
