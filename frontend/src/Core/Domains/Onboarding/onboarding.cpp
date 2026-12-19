#include "onboarding.h"

#include <QVariantMap>

namespace
{
struct Option
{
    const char *id;
    const char *label;
};

constexpr Option interestList[] = {
    {"writing", "Writing"},
    {"research", "Research"},
    {"organizing", "Organizing files"},
    {"software", "Software development"},
    {"exploring", "Just exploring"},
};

struct View
{
    const char *id;
    const char *name;
    const char *description;
    const char *layoutPresetId;
    QStringList shows;
};

const QList<View> &views()
{
    static const QList<View> list{
        {"chat", "Chat", "Just the conversation, with attachments. Add files and tools later, one at a time.", "",
         {QStringLiteral("chat")}},
        {"focused", "Focused", "Chat beside your files and a preview of what you're reading or writing.", "research",
         {QStringLiteral("files"), QStringLiteral("chat"), QStringLiteral("preview")}},
        {"workbench", "Workbench", "Editors in front, a terminal underneath and Chat at the side.", "development",
         {QStringLiteral("files"), QStringLiteral("editor"), QStringLiteral("terminal"), QStringLiteral("chat")}},
        {"custom", "Custom", "Keep your current arrangement and use the layout menu, panels and windows yourself.", "",
         {QStringLiteral("custom")}},
    };
    return list;
}
} // namespace

namespace Onboarding
{
QVariantList interestOptions()
{
    QVariantList result;
    for (const Option &option : interestList) {
        result.append(QVariantMap{{QStringLiteral("id"), QString::fromLatin1(option.id)}, {QStringLiteral("label"), QString::fromLatin1(option.label)}});
    }
    return result;
}

QVariantList startingViews()
{
    QVariantList result;
    for (const View &view : views()) {
        result.append(QVariantMap{
            {QStringLiteral("id"), QString::fromLatin1(view.id)},
            {QStringLiteral("name"), QString::fromLatin1(view.name)},
            {QStringLiteral("description"), QString::fromLatin1(view.description)},
            {QStringLiteral("layoutPresetId"), QString::fromLatin1(view.layoutPresetId)},
            {QStringLiteral("shows"), view.shows},
        });
    }
    return result;
}

QStringList normalizedInterests(const QStringList &interests)
{
    QStringList result;
    for (const Option &option : interestList) {
        const QString id = QString::fromLatin1(option.id);
        if (interests.contains(id)) {
            result.append(id);
        }
    }
    return result;
}

QString suggestedStartingView(const QStringList &interests)
{
    const QStringList known = normalizedInterests(interests);
    if (known.contains(QStringLiteral("software"))) {
        return QStringLiteral("workbench");
    }
    if (known.contains(QStringLiteral("writing")) || known.contains(QStringLiteral("research")) || known.contains(QStringLiteral("organizing"))) {
        return QStringLiteral("focused");
    }
    return QStringLiteral("chat");
}

QString layoutPresetFor(const QString &startingView)
{
    for (const View &view : views()) {
        if (startingView == QLatin1String(view.id)) {
            return QString::fromLatin1(view.layoutPresetId);
        }
    }
    return {};
}

bool isStartingView(const QString &id)
{
    for (const View &view : views()) {
        if (id == QLatin1String(view.id)) {
            return true;
        }
    }
    return false;
}
} // namespace Onboarding
