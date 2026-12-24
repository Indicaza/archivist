// StudioStore: what Archivist's conversational tools can do (through
// Studio::Gateway). They read the draft and change it with the same commands
// as every other surface. They can't authorize spending, and nothing here
// returns a private agent conversation.

#include "studio_store.h"

namespace
{
using Map = QVariantMap;
using List = QVariantList;

Map reply(bool ok, const QString &code = {}, const QString &message = {})
{
    Map out{{QStringLiteral("ok"), ok}};
    if (!code.isEmpty()) {
        out.insert(QStringLiteral("code"), code);
    }
    if (!message.isEmpty()) {
        out.insert(QStringLiteral("message"), message);
    }
    return out;
}

QString clipped(const QString &text, int limit)
{
    return text.size() <= limit ? text : text.left(limit) + QStringLiteral("…");
}
}

QVariantMap StudioStore::handleRequest(const QVariantMap &request)
{
    const QString action = request.value(QStringLiteral("action")).toString();
    const auto state = [this](bool withYaml) {
        Map out = reply(true);
        out.insert(QStringLiteral("open"), isOpen());
        out.insert(QStringLiteral("chatId"), m_chatId);
        List known;
        for (const QVariant &item : m_drafts) {
            const Map draft = item.toMap();
            known.append(Map{{QStringLiteral("draftId"), draft.value(QStringLiteral("id"))}, {QStringLiteral("title"), draft.value(QStringLiteral("title"))}, {QStringLiteral("agents"), draft.value(QStringLiteral("agents"))}});
            if (known.size() >= 12) {
                break;
            }
        }
        out.insert(QStringLiteral("drafts"), known);
        if (!isOpen()) {
            return out;
        }
        out.insert(QStringLiteral("draftId"), m_draftId);
        out.insert(QStringLiteral("title"), title());
        out.insert(QStringLiteral("revision"), m_revision);
        out.insert(QStringLiteral("executable"), m_validation.executable);
        out.insert(QStringLiteral("unsavedChanges"), dirty());
        out.insert(QStringLiteral("savedVersion"), m_savedVersion);
        out.insert(QStringLiteral("layout"), m_layoutMode);
        List agents;
        for (int row = 0; row < m_nodes.count(); ++row) {
            const Map node = m_nodes.get(row);
            const QString id = node.value(QStringLiteral("id")).toString();
            QStringList variantNames;
            for (const QVariant &variant : StudioDocument::variantsOf(m_document, id, QStringLiteral("personality"))) {
                variantNames.append(variant.toMap().value(QStringLiteral("name")).toString() + (variant.toMap().value(QStringLiteral("active")).toBool() ? QStringLiteral(" (in use)") : QString()));
            }
            agents.append(Map{
                {QStringLiteral("reference"), QStringLiteral("@") + id},
                {QStringLiteral("name"), node.value(QStringLiteral("name"))},
                {QStringLiteral("role"), node.value(QStringLiteral("role"))},
                {QStringLiteral("summary"), node.value(QStringLiteral("summary"))},
                {QStringLiteral("model"), QStringLiteral("%1/%2").arg(node.value(QStringLiteral("provider")).toString(), node.value(QStringLiteral("model")).toString())},
                {QStringLiteral("coordinator"), node.value(QStringLiteral("coordinator"))},
                {QStringLiteral("permissions"), node.value(QStringLiteral("permissions"))},
                {QStringLiteral("memoryScopes"), node.value(QStringLiteral("scopes"))},
                {QStringLiteral("personalityVariants"), variantNames},
            });
        }
        out.insert(QStringLiteral("agents"), agents);
        List relationships;
        for (int row = 0; row < m_edges.count(); ++row) {
            const Map edge = m_edges.get(row);
            relationships.append(Map{
                {QStringLiteral("reference"), QStringLiteral("@") + edge.value(QStringLiteral("id")).toString()},
                {QStringLiteral("kind"), edge.value(QStringLiteral("kind"))},
                {QStringLiteral("runs"), edge.value(QStringLiteral("executable"))},
            });
        }
        out.insert(QStringLiteral("relationships"), relationships);
        List problems;
        for (const QVariant &item : m_validation.issues) {
            const Map issue = item.toMap();
            problems.append(Map{{QStringLiteral("severity"), issue.value(QStringLiteral("severity"))}, {QStringLiteral("target"), issue.value(QStringLiteral("target"))},
                                {QStringLiteral("message"), issue.value(QStringLiteral("message"))}, {QStringLiteral("hint"), issue.value(QStringLiteral("hint"))}});
        }
        out.insert(QStringLiteral("issues"), problems);
        // What the person pointed at. A reference names something; it is
        // not permission to do anything the tools couldn't do anyway.
        List selected;
        for (const QVariant &item : contextRefs()) {
            Map entry = item.toMap();
            const auto target = StudioDocument::parseTarget(entry.value(QStringLiteral("reference")).toString());
            if (target && target->kind == QStringLiteral("field") && StudioDocument::variantFields().contains(target->field)) {
                entry.insert(QStringLiteral("text"), clipped(StudioDocument::fieldText(m_document, target->member, target->field), 6000));
            } else if (target && target->kind == QStringLiteral("agent")) {
                entry.insert(QStringLiteral("personality"), clipped(StudioDocument::fieldText(m_document, target->member, QStringLiteral("personality")), 6000));
            }
            selected.append(entry);
        }
        out.insert(QStringLiteral("selection"), selected);
        out.insert(QStringLiteral("talkingTo"), m_talkTarget.isEmpty() ? QStringLiteral("designer") : QStringLiteral("@") + m_talkTarget);
        out.insert(QStringLiteral("spendingAllowed"), m_spendingAllowed);
        if (withYaml) {
            out.insert(QStringLiteral("yaml"), clipped(m_yaml, 40000));
        }
        return out;
    };

    if (action == QStringLiteral("state")) {
        return state(request.value(QStringLiteral("includeYaml")).toBool());
    }
    if (action == QStringLiteral("create")) {
        const QString kind = request.value(QStringLiteral("kind")).toString() == QStringLiteral("agent") ? QStringLiteral("agent") : QStringLiteral("swarm");
        // A swarm starts empty so the commands decide who is in it.
        const QString previous = m_draftId;
        createDraft(request.value(QStringLiteral("title")).toString(), request.value(QStringLiteral("commands")).toList().isEmpty() ? kind : QStringLiteral("swarm"));
        const List commands = request.value(QStringLiteral("commands")).toList();
        if (!commands.isEmpty()) {
            const Map applied = applyAll(commands, QStringLiteral("assistant"));
            if (!applied.value(QStringLiteral("ok")).toBool()) {
                // Nothing half-built is left behind.
                archiveDraft(m_draftId);
                if (!previous.isEmpty()) {
                    openDraft(previous);
                }
                return applied;
            }
            m_undo.clear();
            emit historyChanged();
        }
        emit studioRequested(request.value(QStringLiteral("layout")).toString() == QStringLiteral("immersive") ? QStringLiteral("immersive") : QStringLiteral("workbench"), false);
        return state(false);
    }
    if (action == QStringLiteral("open")) {
        QString id = request.value(QStringLiteral("draftId")).toString();
        const QString wanted = request.value(QStringLiteral("title")).toString().trimmed();
        if (id.isEmpty() && !wanted.isEmpty()) {
            for (const QVariant &item : m_drafts) {
                if (item.toMap().value(QStringLiteral("title")).toString().compare(wanted, Qt::CaseInsensitive) == 0) {
                    id = item.toMap().value(QStringLiteral("id")).toString();
                    break;
                }
            }
        }
        if (id.isEmpty() && wanted.isEmpty()) {
            id = isOpen() ? m_draftId : recentDraftId();
        }
        if (id.isEmpty() || !openDraft(id)) {
            return reply(false, QStringLiteral("NOT_FOUND"), QStringLiteral("There is no such Studio draft. Call with action state to list them."));
        }
        const QString layout = request.value(QStringLiteral("layout")).toString();
        emit studioRequested(layout == QStringLiteral("immersive") || layout == QStringLiteral("workbench") ? layout : m_layoutMode, false);
        return state(false);
    }
    if (!isOpen()) {
        return reply(false, QStringLiteral("NO_DRAFT"), QStringLiteral("No Studio draft is open. Create one or open one first."));
    }
    if (action == QStringLiteral("edit")) {
        if (!request.contains(QStringLiteral("expectedRevision")) || request.value(QStringLiteral("draftId")).toString().isEmpty()) {
            return reply(false, QStringLiteral("INVALID_COMMAND"), QStringLiteral("Pass draftId and expectedRevision from the state you read."));
        }
        // A revision is only meaningful within one draft: a late edit meant
        // for a draft the person has since left must not land on this one,
        // whatever its revision happens to be.
        if (request.value(QStringLiteral("draftId")).toString() != m_draftId) {
            return reply(false, QStringLiteral("STALE_DRAFT"),
                         QStringLiteral("That edit was for another draft; the person has opened a different one since. Read the draft again before changing it."));
        }
        Map applied = applyAll(request.value(QStringLiteral("commands")).toList(), QStringLiteral("assistant"), request.value(QStringLiteral("expectedRevision")).toInt());
        applied.insert(QStringLiteral("draftId"), m_draftId);
        if (applied.value(QStringLiteral("ok")).toBool()) {
            applied.insert(QStringLiteral("executable"), m_validation.executable);
            List problems;
            for (const QVariant &item : m_validation.issues) {
                if (item.toMap().value(QStringLiteral("severity")).toString() != QStringLiteral("note")) {
                    problems.append(Map{{QStringLiteral("target"), item.toMap().value(QStringLiteral("target"))}, {QStringLiteral("message"), item.toMap().value(QStringLiteral("message"))}});
                }
            }
            applied.insert(QStringLiteral("issues"), problems);
        }
        return applied;
    }
    if (action == QStringLiteral("read")) {
        const QString reference = request.value(QStringLiteral("reference")).toString();
        const auto target = StudioDocument::parseTarget(reference);
        if (!target) {
            return reply(false, QStringLiteral("NOT_FOUND"), QStringLiteral("%1 isn't a reference. Use @agent, @agent.personality, @agent.tools or @from->to:kind.").arg(reference));
        }
        Map out = reply(true);
        out.insert(QStringLiteral("reference"), reference);
        out.insert(QStringLiteral("draftId"), m_draftId);
        out.insert(QStringLiteral("revision"), m_revision);
        if (target->kind == QStringLiteral("relationship")) {
            const Map edge = m_edges.byId(StudioDocument::connectionIdFor(m_document, *target));
            if (edge.isEmpty()) {
                return reply(false, QStringLiteral("NOT_FOUND"), QStringLiteral("There is no relationship %1.").arg(reference));
            }
            out.insert(QStringLiteral("relationship"), edge);
            return out;
        }
        if (target->kind == QStringLiteral("swarm")) {
            out.insert(QStringLiteral("swarm"), harness());
            return out;
        }
        const Map found = agent(target->member);
        if (found.isEmpty()) {
            return reply(false, QStringLiteral("NOT_FOUND"), QStringLiteral("There is no agent %1.").arg(target->member));
        }
        if (target->kind == QStringLiteral("field") && StudioDocument::variantFields().contains(target->field)) {
            out.insert(QStringLiteral("text"), StudioDocument::fieldText(m_document, target->member, target->field));
            out.insert(QStringLiteral("variants"), StudioDocument::variantsOf(m_document, target->member, target->field));
            return out;
        }
        Map described = found;
        described.remove(QStringLiteral("x"));
        described.remove(QStringLiteral("y"));
        described.remove(QStringLiteral("placed"));
        out.insert(QStringLiteral("agent"), described);
        return out;
    }
    if (action == QStringLiteral("talk")) {
        const QString reference = request.value(QStringLiteral("agent")).toString();
        if (reference.isEmpty() || reference == QStringLiteral("designer")) {
            talkTo({});
            return reply(true);
        }
        const auto target = StudioDocument::parseTarget(reference.startsWith(QLatin1Char('@')) ? reference : QStringLiteral("@") + reference);
        if (!target || StudioDocument::member(m_document, target->member).isEmpty()) {
            return reply(false, QStringLiteral("NOT_FOUND"), QStringLiteral("There is no agent %1.").arg(reference));
        }
        talkTo(target->member);
        select(QStringLiteral("@") + target->member);
        Map out = reply(true);
        out.insert(QStringLiteral("talkingTo"), QStringLiteral("@") + target->member);
        out.insert(QStringLiteral("note"), QStringLiteral("The chat beside the Studio now goes to this agent directly, in a conversation that is private to it. You are not part of it and can't read it."));
        return out;
    }
    if (action == QStringLiteral("test")) {
        Map options;
        options.insert(QStringLiteral("repeats"), request.value(QStringLiteral("repeats"), 1));
        if (request.contains(QStringLiteral("compare"))) {
            options.insert(QStringLiteral("compare"), request.value(QStringLiteral("compare")));
        }
        Map started = startTest(request.value(QStringLiteral("objective")).toString(), options);
        if (!started.value(QStringLiteral("ok")).toBool() && started.value(QStringLiteral("code")).toString() == QStringLiteral("PAID_NOT_AUTHORIZED")) {
            started.insert(QStringLiteral("message"), QStringLiteral("This test would send paid requests and the person hasn't set a spending limit. Nothing was sent. "
                                                                    "Only they can allow it: ask them to set a limit with the Allow spending control in the Studio's Runs panel, then try again."));
        }
        return started;
    }
    if (action == QStringLiteral("results")) {
        List out;
        const QString wanted = request.value(QStringLiteral("runId")).toString();
        for (const QVariant &item : m_runs) {
            const Map entry = item.toMap();
            if (!wanted.isEmpty() && entry.value(QStringLiteral("id")).toString() != wanted) {
                continue;
            }
            const Map result = entry.value(QStringLiteral("result")).toMap();
            out.append(Map{
                {QStringLiteral("runId"), entry.value(QStringLiteral("id"))},
                {QStringLiteral("label"), entry.value(QStringLiteral("label"))},
                {QStringLiteral("groupId"), entry.value(QStringLiteral("groupId"))},
                {QStringLiteral("objective"), clipped(entry.value(QStringLiteral("objective")).toString(), 400)},
                {QStringLiteral("status"), entry.value(QStringLiteral("status"))},
                {QStringLiteral("summary"), clipped(result.value(QStringLiteral("outcome")).toMap().value(QStringLiteral("summary")).toString(), 3000)},
                {QStringLiteral("usage"), result.value(QStringLiteral("usage"))},
                {QStringLiteral("latencyMs"), result.value(QStringLiteral("latencyMs"))},
                {QStringLiteral("toolCalls"), result.value(QStringLiteral("tools")).toList().size()},
                {QStringLiteral("errors"), result.value(QStringLiteral("errors"))},
                {QStringLiteral("error"), entry.value(QStringLiteral("errorMessage"))},
                {QStringLiteral("draftRevision"), entry.value(QStringLiteral("draftRevision"))},
            });
            if (out.size() >= 8) {
                break;
            }
        }
        Map reply_ = reply(true);
        reply_.insert(QStringLiteral("runs"), out);
        return reply_;
    }
    if (action == QStringLiteral("save_version")) {
        return saveVersion(request.value(QStringLiteral("label")).toString());
    }
    if (action == QStringLiteral("layout")) {
        const QString mode = request.value(QStringLiteral("mode")).toString();
        if (mode != QStringLiteral("workbench") && mode != QStringLiteral("immersive")) {
            return reply(false, QStringLiteral("INVALID_COMMAND"), QStringLiteral("mode is workbench or immersive."));
        }
        emit studioRequested(mode, false);
        return reply(true);
    }
    if (action == QStringLiteral("select")) {
        selectMany(request.value(QStringLiteral("references")).toStringList());
        return reply(true);
    }
    return reply(false, QStringLiteral("INVALID_COMMAND"), QStringLiteral("Unknown Studio action %1.").arg(action));
}
