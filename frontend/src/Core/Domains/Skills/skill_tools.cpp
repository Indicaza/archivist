#include "skill_tools.h"

#include "skill_registry.h"

#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"

namespace SkillTools
{
namespace
{
using namespace AITools::Input;
using AITools::Context;
using AITools::Definition;
using AITools::ToolError;

const SkillPackage::Package offeredPackage(const Context &context, const QString &name, QList<SkillPackage::Package> &available)
{
    if (!context.skills.contains(name)) {
        QStringList names = context.skills.keys();
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("No skill \"%1\" was offered in this conversation.").arg(name),
                        {{QStringLiteral("offered"), names}});
    }
    SkillRegistry::Roots roots;
    roots.libraryRoot = context.libraryRoot;
    available = SkillRegistry::discover(roots);
    const SkillPackage::Package *package = SkillRegistry::find(available, name);
    if (!package || !package->valid()) {
        throw ToolError(QStringLiteral("execution_failed"), QStringLiteral("The skill \"%1\" can't be read now.").arg(name));
    }
    if (package->hash != context.skills.value(name).toString()) {
        // Changed since this run offered it: a run uses the version it pinned.
        throw ToolError(QStringLiteral("execution_failed"), QStringLiteral("The skill \"%1\" changed after this reply started; it isn't loaded.").arg(name));
    }
    return *package;
}

QVariantMap parseName(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("name")});
    return {{QStringLiteral("name"), stringField(map, QStringLiteral("name"), 1, 64, true)}};
}

QVariantMap load(const QVariantMap &input, Context &context)
{
    QList<SkillPackage::Package> available;
    const SkillPackage::Package package = offeredPackage(context, input.value(QStringLiteral("name")).toString(), available);
    QVariantList files;
    for (const SkillPackage::File &file : package.files) {
        files.append(QVariantMap{{QStringLiteral("path"), file.path}, {QStringLiteral("bytes"), file.bytes}});
    }
    return {
        {QStringLiteral("name"), package.name},
        {QStringLiteral("version"), package.version()},
        {QStringLiteral("source"), package.source},
        {QStringLiteral("instructions"), SkillRegistry::framedInstructions(package)},
        {QStringLiteral("files"), files},
        {QStringLiteral("next"), files.isEmpty() ? QString() : QStringLiteral("skills_read opens one of these files when the instructions call for it.")},
    };
}

QVariantMap parseRead(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("name"), QStringLiteral("path")});
    return {{QStringLiteral("name"), stringField(map, QStringLiteral("name"), 1, 64, true)}, {QStringLiteral("path"), stringField(map, QStringLiteral("path"), 1, 300, true)}};
}

QVariantMap read(const QVariantMap &input, Context &context)
{
    QList<SkillPackage::Package> available;
    const SkillPackage::Package package = offeredPackage(context, input.value(QStringLiteral("name")).toString(), available);
    QString error;
    const QString text = SkillPackage::readFile(package, input.value(QStringLiteral("path")).toString(), std::clamp(context.resultBudgetChars, 2000, 32000), &error);
    if (!error.isEmpty()) {
        throw ToolError(QStringLiteral("invalid_input"), error);
    }
    return {{QStringLiteral("name"), package.name}, {QStringLiteral("path"), input.value(QStringLiteral("path"))}, {QStringLiteral("text"), text},
            {QStringLiteral("trusted"), package.trusted()}};
}

QList<Definition> skillTools()
{
    QList<Definition> tools;
    tools.append({
        QStringLiteral("skills_load"), QStringLiteral("Load Skill"),
        QStringLiteral("The full instructions of a skill listed under <skills>, and the files it holds. Load one when it fits the request, before starting."),
        AITools::readOnlyPermission, AITools::skillsMode,
        objectSchema({{QStringLiteral("name"), stringSchema(1, 64, QStringLiteral("A name from <skills>."))}}, {QStringLiteral("name")}),
        parseName, load, [](const QVariantMap &input) { return pick(input, {QStringLiteral("name")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("name"), QStringLiteral("version"), QStringLiteral("source")}); },
    });
    tools.append({
        QStringLiteral("skills_read"), QStringLiteral("Read Skill File"),
        QStringLiteral("One file of a loaded skill (a reference or an example it names), as text."),
        AITools::readOnlyPermission, AITools::skillsMode,
        objectSchema({{QStringLiteral("name"), stringSchema(1, 64)}, {QStringLiteral("path"), stringSchema(1, 300, QStringLiteral("As skills_load listed it."))}},
                     {QStringLiteral("name"), QStringLiteral("path")}),
        parseRead, read, [](const QVariantMap &input) { return pick(input, {QStringLiteral("name"), QStringLiteral("path")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("name"), QStringLiteral("path")}); },
    });
    AITools::applyTraits(tools, {
        {QStringLiteral("skills_load"), AITools::Traits{.family = QStringLiteral("skills"), .useWhen = QStringLiteral("A skill under <skills> fits the request."), .avoidWhen = QStringLiteral("No listed skill fits: just do the work."), .example = QStringLiteral("{\"name\":\"diagnose-build-failure\"}"), .core = true}},
        {QStringLiteral("skills_read"), AITools::Traits{.family = QStringLiteral("skills"), .useWhen = QStringLiteral("A loaded skill points at one of its files."), .example = QStringLiteral("{\"name\":\"review-diff\",\"path\":\"references/checklist.md\"}")}},
    });
    return tools;
}

AITools::SkillsOffer selectSkills(const AITools::SkillsRequest &request)
{
    SkillRegistry::Roots roots;
    roots.libraryRoot = request.libraryRoot;
    const QList<SkillPackage::Package> available = SkillRegistry::discover(roots);
    SkillRegistry::SelectRequest select;
    select.config.mode = request.config.value(QStringLiteral("mode"), QStringLiteral("auto")).toString();
    select.config.assigned = request.config.value(QStringLiteral("assigned")).toStringList();
    select.config.pinned = request.config.value(QStringLiteral("pinned")).toMap();
    select.message = request.message;
    select.maxListed = request.maxListed;
    select.descriptionChars = request.descriptionChars;
    select.maxLoadedChars = request.maxLoadedChars;
    select.libraryReadable = request.libraryReadable;
    const SkillRegistry::Selection selection = SkillRegistry::select(available, select);
    AITools::SkillsOffer offer;
    offer.catalogText = selection.catalogText;
    offer.loadedText = selection.loadedText;
    for (const SkillPackage::Package &package : selection.listed()) {
        offer.allowed.insert(package.name, package.hash);
    }
    offer.record = selection.toMap();
    return offer;
}
}

void registerSkillTools()
{
    AITools::registerToolFamily(skillTools);
    AITools::setSkillHooks({selectSkills});
}
}
