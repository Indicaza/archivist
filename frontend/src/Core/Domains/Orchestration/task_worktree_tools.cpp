#include "task_worktree_tools.h"

#include "agent_tasks.h"
#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Worktrees/git_worktrees.h"
#include "Core/Domains/Worktrees/worktree_repository.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QFileInfo>
#include <QRegularExpression>

using namespace AITools::Input;
using AITools::Context;
using AITools::ToolError;

namespace TaskWorktreeTools
{
namespace
{
QVariantMap requireTask(const Context &context)
{
    if (context.consumer != QStringLiteral("task") || context.taskId.isEmpty() || !context.database) {
        throw ToolError(QStringLiteral("permission_denied"), QStringLiteral("Only a delegated task works in a worktree of its own."));
    }
    return AgentTasks::requireTask(*context.database, context.taskId);
}

QString defaultBranch(const QVariantMap &task)
{
    QString title = task.value(QStringLiteral("assignment")).toMap().value(QStringLiteral("title")).toString().toLower();
    title.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    title = title.left(40);
    while (title.startsWith(QLatin1Char('-'))) {
        title.remove(0, 1);
    }
    while (title.endsWith(QLatin1Char('-'))) {
        title.chop(1);
    }
    return QStringLiteral("agent/%1%2").arg(title.isEmpty() ? QString() : title + QLatin1Char('-'), task.value(QStringLiteral("id")).toString().left(8));
}

QVariantMap parseStart(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("branch")});
    return {{QStringLiteral("branch"), stringField(map, QStringLiteral("branch"), 0, 120, false)}};
}

QVariantMap start(const QVariantMap &input, Context &context)
{
    const QVariantMap task = requireTask(context);
    const QString existing = task.value(QStringLiteral("worktreeLibraryId")).toString();
    if (!existing.isEmpty()) {
        const auto library = LibraryRepository::libraryById(*context.database, existing);
        return {{QStringLiteral("libraryId"), existing}, {QStringLiteral("path"), library ? library->value(QStringLiteral("rootPath")) : QVariant()},
                {QStringLiteral("created"), false}, {QStringLiteral("note"), QStringLiteral("This task already has its worktree; work continues there.")}};
    }
    const QString libraryId = task.value(QStringLiteral("libraryId")).toString();
    if (libraryId.isEmpty()) {
        throw ToolError(QStringLiteral("unavailable"), QStringLiteral("This task has no Library to branch from."));
    }
    QString branch = input.value(QStringLiteral("branch")).toString().trimmed();
    if (branch.isEmpty()) {
        branch = defaultBranch(task);
    }
    const QVariantMap opened = WorktreeRepository::createWorktree(*context.database, libraryId, {{QStringLiteral("branch"), branch}, {QStringLiteral("newBranch"), true}});
    const QVariantMap library = opened.value(QStringLiteral("library")).toMap();
    const QString worktreeLibraryId = library.value(QStringLiteral("id")).toString();
    context.database->prepare(QStringLiteral("UPDATE agent_tasks SET worktree_library_id = ? WHERE id = ?")).bind(1, worktreeLibraryId).bind(2, context.taskId).run();
    // Reads and search work in it from the next call.
    LibraryFiles::scan(*context.database, worktreeLibraryId);
    // The commit it starts from: reviewers see the work as base..HEAD.
    const QString base = GitWorktrees::run(library.value(QStringLiteral("rootPath")).toString(), {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}).output.trimmed();
    AgentTasks::recordEvent(*context.database, context.taskId, QStringLiteral("worktree.started"),
                            {{QStringLiteral("libraryId"), worktreeLibraryId}, {QStringLiteral("branch"), branch},
                             {QStringLiteral("path"), library.value(QStringLiteral("rootPath"))}, {QStringLiteral("base"), base}});
    return {
        {QStringLiteral("libraryId"), worktreeLibraryId},
        {QStringLiteral("branch"), branch},
        {QStringLiteral("path"), library.value(QStringLiteral("rootPath"))},
        {QStringLiteral("created"), true},
        {QStringLiteral("next"), QStringLiteral("Reads, edits, commands and Git now work in this worktree. Edits are written directly; commit with git_commit.")},
    };
}

QVariantMap parseCommit(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("message"), QStringLiteral("paths")});
    QStringList paths = stringListField(map, QStringLiteral("paths"), 50, 1024);
    for (const QString &path : paths) {
        if (path.startsWith(QLatin1Char('-')) || path.startsWith(QLatin1Char('/')) || path.contains(QStringLiteral(".."))) {
            invalid(QStringLiteral("paths"), QStringLiteral("Paths inside the worktree only."));
        }
    }
    return {{QStringLiteral("message"), stringField(map, QStringLiteral("message"), 1, 2000, true)}, {QStringLiteral("paths"), paths}};
}

QVariantMap commit(const QVariantMap &input, Context &context)
{
    const QVariantMap task = requireTask(context);
    const QString worktreeLibraryId = task.value(QStringLiteral("worktreeLibraryId")).toString();
    if (worktreeLibraryId.isEmpty() || !context.isolatedWorktree || context.libraryId != worktreeLibraryId) {
        throw ToolError(QStringLiteral("permission_denied"), QStringLiteral("A task commits only in its own worktree. Call worktree_start first."));
    }
    const auto library = LibraryRepository::libraryById(*context.database, worktreeLibraryId);
    const QString root = library ? library->value(QStringLiteral("rootPath")).toString() : QString();
    const QStringList paths = input.value(QStringLiteral("paths")).toStringList();
    QStringList add{QStringLiteral("add"), QStringLiteral("--")};
    add += paths.isEmpty() ? QStringList{QStringLiteral(".")} : paths;
    const GitWorktrees::CommandResult staged = GitWorktrees::run(root, add);
    if (!staged.ok()) {
        throw ToolError(QStringLiteral("execution_failed"), QStringLiteral("git add failed: %1").arg(staged.errors.trimmed().left(800)));
    }
    if (GitWorktrees::run(root, {QStringLiteral("diff"), QStringLiteral("--cached"), QStringLiteral("--quiet")}).exitCode == 0) {
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("Nothing to commit: no changes are staged."));
    }
    // The person's identity where Git has one; otherwise a clearly
    // automated one. The task id goes in a trailer either way.
    QStringList arguments;
    if (GitWorktrees::run(root, {QStringLiteral("config"), QStringLiteral("user.email")}).output.trimmed().isEmpty()) {
        arguments << QStringLiteral("-c") << QStringLiteral("user.name=Archivist agent") << QStringLiteral("-c") << QStringLiteral("user.email=agent@archivist.invalid");
    }
    const QString message = input.value(QStringLiteral("message")).toString().trimmed() + QStringLiteral("\n\nArchivist-Task: ") + context.taskId;
    arguments << QStringLiteral("commit") << QStringLiteral("--no-verify") << QStringLiteral("-m") << message;
    const GitWorktrees::CommandResult committed = GitWorktrees::run(root, arguments, 60000);
    if (!committed.ok()) {
        throw ToolError(QStringLiteral("execution_failed"), QStringLiteral("git commit failed: %1").arg((committed.errors + committed.output).trimmed().left(800)));
    }
    const QString sha = GitWorktrees::run(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}).output.trimmed();
    const QString stat = GitWorktrees::run(root, {QStringLiteral("show"), QStringLiteral("--stat"), QStringLiteral("--format="), QStringLiteral("HEAD")}).output.trimmed();
    AgentTasks::recordEvent(*context.database, context.taskId, QStringLiteral("worktree.committed"), {{QStringLiteral("sha"), sha}, {QStringLiteral("libraryId"), worktreeLibraryId}});
    return {{QStringLiteral("sha"), sha}, {QStringLiteral("stat"), stat.left(4000)}, {QStringLiteral("pushed"), false}};
}

QList<AITools::Definition> tools()
{
    QList<AITools::Definition> list;
    list.append({
        QStringLiteral("worktree_start"), QStringLiteral("Start Own Worktree"),
        QStringLiteral("Make a Git worktree and new branch for this task from its Library, and work there from now on. Edits there are written directly."),
        AITools::safeLocalMutationPermission, AITools::worktreeMode,
        objectSchema({{QStringLiteral("branch"), stringSchema(0, 120, QStringLiteral("New branch name; \"\" picks agent/<title>-<id>."))}}, {QStringLiteral("branch")}),
        parseStart, start, [](const QVariantMap &input) { return input; },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("libraryId"), QStringLiteral("branch"), QStringLiteral("created")}); },
    });
    list.append({
        QStringLiteral("git_commit"), QStringLiteral("Commit In Own Worktree"),
        QStringLiteral("Commit this task's changes in its own worktree. Never pushes."),
        AITools::safeLocalMutationPermission, AITools::worktreeMode,
        objectSchema({{QStringLiteral("message"), stringSchema(1, 2000)}, {QStringLiteral("paths"), stringArraySchema(50, 1024, QStringLiteral("Files to commit; [] commits every change."))}},
                     {QStringLiteral("message"), QStringLiteral("paths")}),
        parseCommit, commit, [](const QVariantMap &input) { return pick(input, {QStringLiteral("paths")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("sha"), QStringLiteral("pushed")}); },
    });
    AITools::applyTraits(list, {
        {QStringLiteral("worktree_start"), AITools::Traits{.family = QStringLiteral("worktree"), .useWhen = QStringLiteral("Before changing code in a bounded engineering task."), .avoidWhen = QStringLiteral("Read-only investigation."), .example = QStringLiteral("{\"branch\":\"\"}"), .sideEffects = QStringLiteral("workspace"), .idempotent = true, .provenance = QStringLiteral("orchestration")}},
        {QStringLiteral("git_commit"), AITools::Traits{.family = QStringLiteral("worktree"), .useWhen = QStringLiteral("The change builds and its tests pass."), .avoidWhen = QStringLiteral("Before verifying the change."), .example = QStringLiteral("{\"message\":\"Fix the retry count\",\"paths\":[]}"), .sideEffects = QStringLiteral("writes"), .idempotent = false, .undo = QStringLiteral("The branch keeps history; nothing is pushed."), .provenance = QStringLiteral("orchestration")}},
    });
    return list;
}
}

QString workReport(CoreDatabase &database, const QVariantMap &task)
{
    const QString worktreeLibraryId = task.value(QStringLiteral("worktreeLibraryId")).toString();
    if (worktreeLibraryId.isEmpty()) {
        return {};
    }
    QString branch;
    QString base;
    for (const QVariant &item : AgentTasks::events(database, task.value(QStringLiteral("id")).toString())) {
        const QVariantMap event = item.toMap();
        if (event.value(QStringLiteral("eventType")).toString() == QStringLiteral("worktree.started")) {
            branch = event.value(QStringLiteral("payload")).toMap().value(QStringLiteral("branch")).toString();
            base = event.value(QStringLiteral("payload")).toMap().value(QStringLiteral("base")).toString();
        }
    }
    const auto library = LibraryRepository::libraryById(database, worktreeLibraryId);
    const QString root = library ? library->value(QStringLiteral("rootPath")).toString() : QString();
    QStringList lines{QStringLiteral("Its own branch, read from Git by Archivist (not the delegate's words): %1, worktree Library %2%3")
                          .arg(branch.isEmpty() ? QStringLiteral("(unknown)") : branch, worktreeLibraryId,
                               base.isEmpty() ? QString() : QStringLiteral(", from %1").arg(base.left(12)))};
    if (root.isEmpty() || !QFileInfo::exists(root)) {
        lines.append(QStringLiteral("The worktree is gone; its changes can't be inspected."));
        return lines.join(QLatin1Char('\n'));
    }
    const QString range = base.isEmpty() ? QStringLiteral("HEAD") : base + QStringLiteral("..HEAD");
    const QString commits = GitWorktrees::run(root, {QStringLiteral("log"), QStringLiteral("--format=%h %s"), QStringLiteral("-20"), range}).output.trimmed();
    lines.append(commits.isEmpty() ? QStringLiteral("Commits: none.") : QStringLiteral("Commits:\n") + commits);
    if (!base.isEmpty() && !commits.isEmpty()) {
        lines.append(QStringLiteral("Changed since %1:\n%2").arg(base.left(12), GitWorktrees::run(root, {QStringLiteral("diff"), QStringLiteral("--stat"), range}).output.trimmed().left(2000)));
    }
    const QString pending = GitWorktrees::run(root, {QStringLiteral("status"), QStringLiteral("--porcelain")}).output.trimmed();
    lines.append(pending.isEmpty() ? QStringLiteral("Nothing uncommitted.") : QStringLiteral("Uncommitted:\n") + pending.left(2000));
    return lines.join(QLatin1Char('\n'));
}

void registerTaskWorktreeTools()
{
    AITools::registerToolFamily(tools);
}
}
