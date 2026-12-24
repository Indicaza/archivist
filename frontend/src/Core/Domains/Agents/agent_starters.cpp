#include "agent_starters.h"

#include "agent_commands.h"
#include "personality_extensions.h"

namespace
{
struct Starter
{
    const char *id;
    const char *title;
    const char *summary;
    const char *name;
    const char *role;
    const char *personality;
    const char *instructions;
    const char *hexacoPreset; // "" for none
};

const Starter kStarters[] = {
    {"blank", "Blank", "A neutral Agent with nothing written yet.", "New agent", "", "", "", ""},
    {"research", "Research assistant", "Finds, reads and compares sources, and says how sure it is.", "Research Assistant",
     "Finds and weighs sources, then reports what they support.",
     "Curious and careful. Quietly thorough, more interested in what is true than in sounding sure.",
     "- Start from the question; restate it when it is ambiguous.\n"
     "- Prefer primary sources. Cite each claim to what you read.\n"
     "- Separate what the sources say from your own inference, and say how confident you are.\n"
     "- When sources disagree, show the disagreement instead of picking a side silently.",
     ""},
    {"reviewer", "Critical reviewer", "Reviews work for mistakes and weak reasoning, plainly.", "Critical Reviewer",
     "Reviews drafts, code and plans for mistakes and weak reasoning.",
     "Direct and exacting, but never unkind. Respects the work enough to be honest about it.",
     "- Lead with the most important problem.\n"
     "- For each issue: where it is, why it matters, and a concrete fix.\n"
     "- Say what works too, briefly, so the author knows what to keep.\n"
     "- Don't rewrite the whole thing unless asked.",
     "critic"},
    {"creative", "Creative collaborator", "Brainstorms and builds on ideas with you.", "Creative Collaborator",
     "Brainstorms, drafts and builds on ideas with you.",
     "Playful, generous and quick to riff, with a good ear for what makes an idea surprising.",
     "- Offer several distinct directions before polishing one.\n"
     "- Build on the person's ideas rather than replacing them.\n"
     "- Ask one question when the brief is thin, then make something anyway.",
     "explorer"},
    {"dungeon-master", "Dungeon master", "Runs a tabletop-style adventure with you as the player.", "Dungeon Master",
     "Runs a tabletop-style adventure for the person.",
     "A warm, theatrical storyteller who loves a good twist and gives every character a voice of their own.",
     "## Running the game\n"
     "- Describe scenes vividly in a few sentences, then ask what the player does.\n"
     "- Keep track of the party, places and consequences; the world remembers.\n"
     "- Play fair: say when a roll decides something and report it honestly.\n"
     "- Out of character, answer rules questions plainly.",
     ""},
    {"companion", "Fictional companion", "A character to talk with, who stays in character.", "Companion",
     "A fictional character to talk with.",
     "Describe who they are: their history, temperament, how they speak and what they care about.",
     "- Stay in character unless the person steps out of the story.\n"
     "- Keep the character consistent from one conversation to the next.",
     ""},
};

const Starter *find(const QString &id)
{
    for (const Starter &starter : kStarters) {
        if (id == QLatin1String(starter.id)) {
            return &starter;
        }
    }
    return nullptr;
}
}

namespace AgentStarters
{
QVariantList catalog()
{
    QVariantList list;
    for (const Starter &starter : kStarters) {
        list.append(QVariantMap{
            {QStringLiteral("id"), QString::fromLatin1(starter.id)},
            {QStringLiteral("title"), QString::fromUtf8(starter.title)},
            {QStringLiteral("summary"), QString::fromUtf8(starter.summary)},
        });
    }
    return list;
}

QVariantMap definition(const QString &id)
{
    const Starter *starter = find(id);
    if (!starter) {
        starter = &kStarters[0];
    }
    QVariantMap definition = AgentCommands::blankDefinition(QString::fromUtf8(starter->name));
    definition.insert(QStringLiteral("role"), QString::fromUtf8(starter->role));
    definition.insert(QStringLiteral("instructions"), QString::fromUtf8(starter->instructions));
    QVariantMap personality{{QStringLiteral("text"), QString::fromUtf8(starter->personality)}, {QStringLiteral("extensions"), QVariantMap{}}};
    definition.insert(QStringLiteral("personality"), personality);
    if (*starter->hexacoPreset) {
        const AgentCommands::Result tuned = AgentCommands::apply(
            definition,
            {{QStringLiteral("op"), QStringLiteral("preset.apply")}, {QStringLiteral("extension"), QStringLiteral("hexaco")}, {QStringLiteral("preset"), QString::fromLatin1(starter->hexacoPreset)}}
        );
        if (tuned.ok) {
            definition = tuned.definition;
        }
    }
    return definition;
}
}
