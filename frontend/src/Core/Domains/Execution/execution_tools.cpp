#include "execution_tools.h"

#include "command_jobs.h"
#include "command_sandbox.h"
#include "project_commands.h"

#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Domains/AI/ai_tools_read.h"
#include "Core/Domains/Workspace/workspace_gateway.h"
#include "Core/Domains/Worktrees/git_worktrees.h"
#include "Core/core_error.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

namespace ExecutionTools
{
namespace
{
using namespace AITools::Input;
using AITools::Context;
using AITools::Definition;
using AITools::ToolError;

QString workRoot(const Context &context)
{
    if (context.libraryRoot.isEmpty() || !QFileInfo(context.libraryRoot).isDir()) {
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("This conversation has no Library folder to work in."));
    }
    return QFileInfo(context.libraryRoot).absoluteFilePath();
}

// A path relative to the Library root, checked: no traversal, no option-like
// names, never absolute.
QString relativePath(const QString &value, const QString &key)
{
    QString path = QDir::fromNativeSeparators(value.trimmed());
    while (path.startsWith(QStringLiteral("./"))) {
        path = path.mid(2);
    }
    if (path == QStringLiteral(".")) {
        path.clear();
    }
    if (path.startsWith(QLatin1Char('/')) || path.startsWith(QLatin1Char('-')) || QDir::isAbsolutePath(path)
        || path.split(QLatin1Char('/')).contains(QStringLiteral(".."))) {
        invalid(key, QStringLiteral("Use a path inside the Library, without \"..\"."));
    }
    return path;
}

QString refField(const QVariantMap &map, const QString &key)
{
    // A branch, tag or commit; never an option, a range or a path escape.
    const QString ref = stringField(map, key, 0, 200, true);
    static const QRegularExpression safe(QStringLiteral(R"(^[A-Za-z0-9._/@{}~^-]*$)"));
    if (ref.startsWith(QLatin1Char('-')) || !safe.match(ref).hasMatch() || ref.contains(QStringLiteral(".."))) {
        invalid(key, QStringLiteral("Expected a branch, tag or commit (letters, digits, . _ / - ~ ^), not a range."));
    }
    return ref;
}

// ---- job results ----

// What the model sees of a job: outcome, the first problems, test counts,
// a short tail and where the full log is. Never the whole log.
QVariantMap compactJob(const QVariantMap &job, int tailLines = 12)
{
    const QVariantMap summary = job.value(QStringLiteral("summary")).toMap();
    const QVariantMap log = job.value(QStringLiteral("log")).toMap();
    QStringList tail = summary.value(QStringLiteral("tail")).toStringList();
    if (tail.size() > tailLines) {
        tail = tail.mid(tail.size() - tailLines);
    }
    const QString status = job.value(QStringLiteral("status")).toString();
    QVariantMap result{
        {QStringLiteral("jobId"), job.value(QStringLiteral("id"))},
        {QStringLiteral("status"), status},
        {QStringLiteral("exitCode"), job.value(QStringLiteral("exitCode"))},
        {QStringLiteral("label"), job.value(QStringLiteral("label"))},
        {QStringLiteral("isolation"), job.value(QStringLiteral("isolation"))},
        {QStringLiteral("network"), summary.value(QStringLiteral("policy")).toMap().value(QStringLiteral("effective")).toMap().value(QStringLiteral("network"))},
        {QStringLiteral("log"), QVariantMap{
            {QStringLiteral("artifact"), log.value(QStringLiteral("artifact"))},
            {QStringLiteral("lines"), summary.value(QStringLiteral("lines"))},
            {QStringLiteral("bytes"), log.value(QStringLiteral("bytes"))},
            {QStringLiteral("sha256"), log.value(QStringLiteral("sha256"))},
        }},
    };
    if (job.contains(QStringLiteral("durationMs"))) {
        result.insert(QStringLiteral("durationMs"), job.value(QStringLiteral("durationMs")));
    }
    if (status == CommandJobs::queued || status == CommandJobs::running) {
        result.insert(QStringLiteral("next"), QStringLiteral("Still running: call job_wait with this jobId, or do other work first."));
        return result;
    }
    result.insert(QStringLiteral("problems"), summary.value(QStringLiteral("problems")));
    result.insert(QStringLiteral("errorCount"), summary.value(QStringLiteral("errorCount")));
    result.insert(QStringLiteral("warningCount"), summary.value(QStringLiteral("warningCount")));
    if (summary.contains(QStringLiteral("tests"))) {
        result.insert(QStringLiteral("tests"), summary.value(QStringLiteral("tests")));
    }
    if (summary.contains(QStringLiteral("note"))) {
        result.insert(QStringLiteral("note"), summary.value(QStringLiteral("note")));
    }
    if (summary.contains(QStringLiteral("logCutAtBytes"))) {
        result.insert(QStringLiteral("logCutAtBytes"), summary.value(QStringLiteral("logCutAtBytes")));
    }
    result.insert(QStringLiteral("tail"), tail);
    if (status != CommandJobs::completed) {
        result.insert(QStringLiteral("next"), QStringLiteral("job_output reads more of the log: pass a pattern (an error text or a file name) or a line range."));
    }
    return result;
}

QVariantMap jobSummary(const QVariantMap &output)
{
    QVariantMap summary = pick(output, {QStringLiteral("jobId"), QStringLiteral("status"), QStringLiteral("exitCode"), QStringLiteral("isolation"),
                                        QStringLiteral("network"), QStringLiteral("durationMs"), QStringLiteral("errorCount")});
    if (output.contains(QStringLiteral("tests"))) {
        const QVariantMap tests = output.value(QStringLiteral("tests")).toMap();
        summary.insert(QStringLiteral("tests"), pick(tests, {QStringLiteral("passed"), QStringLiteral("failed"), QStringLiteral("skipped")}));
    }
    summary.insert(QStringLiteral("logSha256"), output.value(QStringLiteral("log")).toMap().value(QStringLiteral("sha256")));
    return summary;
}

// A job of this conversation or task, or an error that says so.
QVariantMap ownJob(Context &context, const QString &jobId)
{
    const QVariantMap job = CommandJobs::job(*context.database, jobId);
    const bool ours = !job.isEmpty()
        && ((!context.chatId.isEmpty() && job.value(QStringLiteral("chatId")).toString() == context.chatId)
            || (!context.taskId.isEmpty() && job.value(QStringLiteral("taskId")).toString() == context.taskId));
    if (!ours) {
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("No job %1 in this conversation.").arg(jobId),
                        {{QStringLiteral("hint"), QStringLiteral("Use the jobId run_command returned.")}});
    }
    return job;
}

// A chat's reply waits in its own worker; a delegated task never blocks
// its runner: the runner holds the turn and resumes it when the job ends
// (TaskRunner, CommandJobs::addFinishedListener).
int waitMilliseconds(Context &context, int seconds)
{
    return context.consumer == QStringLiteral("task") ? 0 : std::max(0, seconds) * 1000;
}

// ---- project_commands ----

QVariantMap parseNothing(const QVariant &input)
{
    return strictObject(input, {});
}

QVariantMap projectCommands(const QVariantMap &, Context &context)
{
    const QString root = workRoot(context);
    const CommandSandbox::Isolation isolation = CommandSandbox::available();
    return {
        {QStringLiteral("commands"), ProjectCommands::detect(root)},
        {QStringLiteral("isolation"), isolation.toMap()},
    };
}

// ---- run_command ----

const QStringList &runKeys()
{
    static const QStringList keys{QStringLiteral("argv"), QStringLiteral("cwd"), QStringLiteral("kind"), QStringLiteral("timeoutSeconds"),
                                  QStringLiteral("waitSeconds"), QStringLiteral("network")};
    return keys;
}

QVariantMap parseRun(const QVariant &input)
{
    const QVariantMap map = strictObject(input, runKeys());
    const QStringList argv = stringListField(map, QStringLiteral("argv"), 64, 2000, true);
    if (argv.isEmpty()) {
        invalid(QStringLiteral("argv"), QStringLiteral("Give the program and its arguments, like [\"npm\", \"test\"]."));
    }
    return {
        {QStringLiteral("argv"), argv},
        {QStringLiteral("cwd"), relativePath(stringField(map, QStringLiteral("cwd"), 0, 500, true), QStringLiteral("cwd"))},
        {QStringLiteral("kind"), enumField(map, QStringLiteral("kind"), {QStringLiteral("command"), QStringLiteral("build"), QStringLiteral("test"), QStringLiteral("lint")})},
        {QStringLiteral("timeoutSeconds"), intField(map, QStringLiteral("timeoutSeconds"), 1, 3600)},
        {QStringLiteral("waitSeconds"), intField(map, QStringLiteral("waitSeconds"), 0, 600)},
        {QStringLiteral("network"), boolField(map, QStringLiteral("network"))},
    };
}

QVariantMap runCommand(const QVariantMap &input, Context &context)
{
    const QString root = workRoot(context);
    CommandJobs::Spec spec;
    spec.toolId = context.toolId.isEmpty() ? QStringLiteral("run_command") : context.toolId;
    spec.runId = context.runId;
    spec.chatId = context.chatId;
    spec.taskId = context.taskId;
    spec.kind = input.value(QStringLiteral("kind")).toString();
    spec.argv = input.value(QStringLiteral("argv")).toStringList();
    spec.label = spec.argv.join(QLatin1Char(' ')).left(200);
    spec.workRoot = root;
    spec.workingDirectory = QDir(root).filePath(input.value(QStringLiteral("cwd")).toString());
    // The model's network flag is a request; the person's permissions decide.
    spec.network = input.value(QStringLiteral("network")).toBool();
    spec.networkAuthorized = context.grantedPermissions.contains(AgentPolicy::codeNetwork);
    spec.withoutSandboxAuthorized = context.grantedPermissions.contains(AgentPolicy::codeUnsandboxed);
    // A delegated task changes files only in its own worktree. Elsewhere
    // (its given Library, a reviewed task's worktree) the folder is
    // read-only; a chat writes its Library's folder as before.
    spec.workWritable = context.consumer != QStringLiteral("task") || context.isolatedWorktree;
    spec.timeoutSeconds = input.value(QStringLiteral("timeoutSeconds")).toInt();
    QString jobId;
    try {
        jobId = CommandJobs::start(*context.database, spec);
    } catch (const CoreError &error) {
        throw ToolError(QStringLiteral("execution_failed"), error.message(), error.details());
    }
    const QVariantMap job = CommandJobs::wait(*context.database, jobId, waitMilliseconds(context, input.value(QStringLiteral("waitSeconds")).toInt()),
                                              context.cancelled);
    if (context.cancelled && context.cancelled()) {
        // The reply was cancelled: the command goes with it.
        CommandJobs::cancel(jobId);
    }
    return compactJob(job);
}

// ---- job_wait / job_cancel / job_output ----

QVariantMap parseWait(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("jobId"), QStringLiteral("waitSeconds")});
    return {
        {QStringLiteral("jobId"), stringField(map, QStringLiteral("jobId"), 1, 80, true)},
        {QStringLiteral("waitSeconds"), intField(map, QStringLiteral("waitSeconds"), 0, 600)},
    };
}

QVariantMap jobWait(const QVariantMap &input, Context &context)
{
    const QString jobId = ownJob(context, input.value(QStringLiteral("jobId")).toString()).value(QStringLiteral("id")).toString();
    return compactJob(CommandJobs::wait(*context.database, jobId, waitMilliseconds(context, input.value(QStringLiteral("waitSeconds")).toInt()), context.cancelled));
}

QVariantMap parseJobId(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("jobId")});
    return {{QStringLiteral("jobId"), stringField(map, QStringLiteral("jobId"), 1, 80, true)}};
}

QVariantMap jobCancel(const QVariantMap &input, Context &context)
{
    const QString jobId = ownJob(context, input.value(QStringLiteral("jobId")).toString()).value(QStringLiteral("id")).toString();
    const bool stopping = CommandJobs::cancel(jobId);
    return compactJob(CommandJobs::wait(*context.database, jobId, stopping ? 8000 : 0));
}

QVariantMap parseOutput(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("jobId"), QStringLiteral("startLine"), QStringLiteral("lineCount"), QStringLiteral("pattern"), QStringLiteral("context")});
    return {
        {QStringLiteral("jobId"), stringField(map, QStringLiteral("jobId"), 1, 80, true)},
        {QStringLiteral("startLine"), intField(map, QStringLiteral("startLine"), 0, 100000000)},
        {QStringLiteral("lineCount"), intField(map, QStringLiteral("lineCount"), 0, 400)},
        {QStringLiteral("pattern"), stringField(map, QStringLiteral("pattern"), 0, 200)},
        {QStringLiteral("context"), intField(map, QStringLiteral("context"), 0, 20)},
    };
}

QVariantMap jobOutput(const QVariantMap &input, Context &context)
{
    const QVariantMap job = ownJob(context, input.value(QStringLiteral("jobId")).toString());
    const int budget = std::clamp(context.resultBudgetChars - 1000, 2000, 24000);
    QVariantMap result = CommandJobs::output(*context.database, job.value(QStringLiteral("id")).toString(), input.value(QStringLiteral("startLine")).toInt(),
                                             input.value(QStringLiteral("lineCount")).toInt(), input.value(QStringLiteral("pattern")).toString(),
                                             input.value(QStringLiteral("context")).toInt(), budget);
    result.insert(QStringLiteral("status"), job.value(QStringLiteral("status")));
    return result;
}

// ---- showing a job: "open the last build log", "go to the first error" ----

QVariantMap parseJobShow(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("target"), QStringLiteral("kind"), QStringLiteral("jobId")});
    return {
        {QStringLiteral("target"), enumField(map, QStringLiteral("target"), {QStringLiteral("log"), QStringLiteral("first_error")})},
        {QStringLiteral("kind"), enumField(map, QStringLiteral("kind"), {QString(), QStringLiteral("build"), QStringLiteral("test")})},
        {QStringLiteral("jobId"), stringField(map, QStringLiteral("jobId"), 0, 80, true, QString())},
    };
}

// The job asked about: the given one, else this conversation's latest (of
// the kind asked for, when there is one).
QVariantMap chosenJob(Context &context, const QVariantMap &input)
{
    if (!input.value(QStringLiteral("jobId")).toString().isEmpty()) {
        return ownJob(context, input.value(QStringLiteral("jobId")).toString());
    }
    const QString kind = input.value(QStringLiteral("kind")).toString();
    const QVariantList jobs = CommandJobs::jobs(*context.database, context.chatId, context.taskId, 20);
    for (const QVariant &value : jobs) {
        if (kind.isEmpty() || value.toMap().value(QStringLiteral("kind")).toString() == kind) {
            return value.toMap();
        }
    }
    if (!jobs.isEmpty()) {
        return jobs.first().toMap();
    }
    throw ToolError(QStringLiteral("not_found"), QStringLiteral("No command has run in this conversation yet."));
}

QVariantMap jobShow(const QVariantMap &input, Context &context)
{
    const QVariantMap job = chosenJob(context, input);
    const QVariantMap summary = job.value(QStringLiteral("summary")).toMap();
    const QString label = job.value(QStringLiteral("label")).toString();
    QVariantMap result = compactJob(job, 20);
    if (input.value(QStringLiteral("target")).toString() == QStringLiteral("log")) {
        const QString status = job.value(QStringLiteral("status")).toString();
        QString reply = QStringLiteral("The last %1 was `%2`: %3").arg(job.value(QStringLiteral("kind")).toString(), label, status);
        if (!job.value(QStringLiteral("exitCode")).isNull()) {
            reply += QStringLiteral(", exit %1").arg(job.value(QStringLiteral("exitCode")).toInt());
        }
        const QStringList tail = result.value(QStringLiteral("tail")).toStringList();
        reply += tail.isEmpty() ? QStringLiteral(". It printed nothing.") : QStringLiteral(". Its last lines:\n\n```text\n%1\n```").arg(tail.join(QLatin1Char('\n')));
        reply += QStringLiteral("\n\nFull log: %1 lines, `job:%2`.").arg(summary.value(QStringLiteral("lines")).toInt()).arg(job.value(QStringLiteral("id")).toString());
        result.insert(QStringLiteral("reply"), reply);
        return result;
    }
    // The first problem with a place: opened in the editor at its line.
    QVariantMap first;
    for (const QVariant &value : summary.value(QStringLiteral("problems")).toList()) {
        if (!value.toMap().value(QStringLiteral("file")).toString().isEmpty() && value.toMap().value(QStringLiteral("line")).toInt() > 0) {
            first = value.toMap();
            break;
        }
    }
    if (first.isEmpty()) {
        throw ToolError(QStringLiteral("not_found"), QStringLiteral("`%1` reported no error with a file and line.").arg(label));
    }
    QString file = first.value(QStringLiteral("file")).toString();
    if (QFileInfo(file).isRelative()) {
        file = QDir(job.value(QStringLiteral("workingDirectory")).toString()).filePath(file);
    }
    file = QDir::cleanPath(file);
    const int line = first.value(QStringLiteral("line")).toInt();
    const QVariantMap opened = Workspace::Gateway::call({
        {QStringLiteral("action"), QStringLiteral("location")},
        {QStringLiteral("path"), file},
        {QStringLiteral("line"), line},
        {QStringLiteral("column"), first.value(QStringLiteral("column")).toInt()},
        {QStringLiteral("runId"), context.runId},
        {QStringLiteral("chatId"), context.chatId},
        {QStringLiteral("explicit"), context.workspaceExplicit},
    });
    const QString shown = QStringLiteral("%1:%2").arg(QFileInfo(file).fileName()).arg(line);
    result.insert(QStringLiteral("problem"), first);
    result.insert(QStringLiteral("opened"), opened.value(QStringLiteral("ok")).toBool());
    result.insert(QStringLiteral("reply"), opened.value(QStringLiteral("ok")).toBool()
                                               ? QStringLiteral("Opened %1: %2").arg(shown, first.value(QStringLiteral("message")).toString())
                                               : QStringLiteral("The first error is at %1: %2 (%3)").arg(shown, first.value(QStringLiteral("message")).toString(),
                                                                                                  opened.value(QStringLiteral("error")).toString()));
    return result;
}

// ---- git ----

// Every Git read sees only the Library's folder (GitWorktrees::Scope): a
// Library may be a subfolder of a larger repository, and the rest of that
// repository isn't part of what the Agent was allowed to read. Commands run
// from the repository's top level with the Library's pathspec, so Git never
// produces output for other folders; paths that come back are checked again.
GitWorktrees::Scope gitScope(const Context &context)
{
    const GitWorktrees::Scope scope = GitWorktrees::scope(workRoot(context));
    if (!scope.valid()) {
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("This Library isn't inside a Git repository."));
    }
    return scope;
}

QString git(const GitWorktrees::Scope &scope, const QStringList &arguments, int timeoutMs = 30000)
{
    const GitWorktrees::CommandResult result = GitWorktrees::run(scope.repository.topLevel, QStringList{QStringLiteral("-c"), QStringLiteral("core.quotepath=off"), QStringLiteral("--no-pager")} + arguments, timeoutMs);
    if (!result.ok()) {
        const QString message = result.errors.trimmed().isEmpty() ? result.output.trimmed() : result.errors.trimmed();
        throw ToolError(QStringLiteral("execution_failed"), message.isEmpty() ? QStringLiteral("git failed.") : message.left(600));
    }
    return result.output;
}

// A path Git printed with --relative: inside the Library, or not shown.
bool libraryRelative(const QString &path)
{
    return !path.isEmpty() && !path.startsWith(QStringLiteral("../")) && !path.startsWith(QLatin1Char('/')) && !QDir::isAbsolutePath(path)
        && !path.split(QLatin1Char('/')).contains(QStringLiteral(".."));
}

QString scopeNote(const GitWorktrees::Scope &scope)
{
    return scope.wholeRepository() ? QString()
                                   : QStringLiteral("This Library is the folder %1 of its repository: Git results cover only that folder, with paths relative to it.").arg(scope.prefix);
}

QVariantMap withScope(QVariantMap result, const GitWorktrees::Scope &scope)
{
    if (!scope.wholeRepository()) {
        result.insert(QStringLiteral("scope"), scopeNote(scope));
    }
    return result;
}

QVariantMap gitStatus(const QVariantMap &, Context &context)
{
    const GitWorktrees::Scope scope = gitScope(context);
    const GitWorktrees::Status status = GitWorktrees::scopedStatus(scope);
    if (!status.available) {
        throw ToolError(QStringLiteral("execution_failed"), status.error.isEmpty() ? QStringLiteral("git status failed.") : status.error);
    }
    QVariantList changes;
    for (const auto &change : status.changes) {
        if (changes.size() >= 200) {
            break;
        }
        changes.append(QVariantMap{{QStringLiteral("path"), change.path}, {QStringLiteral("code"), QString(change.code)}});
    }
    // Branch, head and ahead/behind are the repository's: identifiers and
    // counts, no paths or contents.
    return withScope({
        {QStringLiteral("branch"), status.branch},
        {QStringLiteral("head"), status.head.left(12)},
        {QStringLiteral("detached"), status.detached},
        {QStringLiteral("upstream"), status.upstream},
        {QStringLiteral("ahead"), status.ahead},
        {QStringLiteral("behind"), status.behind},
        {QStringLiteral("dirty"), !status.changes.isEmpty()},
        {QStringLiteral("changes"), changes},
        {QStringLiteral("changeCount"), status.changes.size()},
        {QStringLiteral("operation"), status.operation},
        {QStringLiteral("codes"), QStringLiteral("? untracked, A added, M modified, D deleted, R renamed, U conflicted, S staged only")},
    }, scope);
}

QVariantMap parseDiff(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("base"), QStringLiteral("paths"), QStringLiteral("staged"), QStringLiteral("statOnly")});
    QStringList paths;
    for (const QString &path : stringListField(map, QStringLiteral("paths"), 40, 500)) {
        const QString clean = relativePath(path, QStringLiteral("paths"));
        if (!clean.isEmpty()) {
            paths.append(clean);
        }
    }
    return {
        {QStringLiteral("base"), refField(map, QStringLiteral("base"))},
        {QStringLiteral("paths"), paths},
        {QStringLiteral("staged"), boolField(map, QStringLiteral("staged"))},
        {QStringLiteral("statOnly"), boolField(map, QStringLiteral("statOnly"))},
    };
}

QVariantMap gitDiff(const QVariantMap &input, Context &context)
{
    const GitWorktrees::Scope scope = gitScope(context);
    QStringList base{QStringLiteral("diff"), QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff")};
    base += scope.relativeOption();
    if (input.value(QStringLiteral("staged")).toBool()) {
        base.append(QStringLiteral("--cached"));
    }
    const QString ref = input.value(QStringLiteral("base")).toString();
    if (!ref.isEmpty()) {
        base.append(ref);
    }
    QStringList pathspec{QStringLiteral("--")};
    pathspec.append(scope.pathspec(input.value(QStringLiteral("paths")).toStringList()));

    QVariantList files;
    int added = 0;
    int removed = 0;
    for (const QString &line : git(scope, base + QStringList{QStringLiteral("--numstat"), QStringLiteral("--no-renames")} + pathspec).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QStringList parts = line.split(QLatin1Char('\t'));
        if (parts.size() < 3) {
            continue;
        }
        const QString path = parts.mid(2).join(QLatin1Char('\t'));
        if (!libraryRelative(path)) {
            continue;
        }
        const bool binary = parts.at(0) == QStringLiteral("-");
        added += parts.at(0).toInt();
        removed += parts.at(1).toInt();
        if (files.size() < 300) {
            files.append(QVariantMap{{QStringLiteral("path"), path}, {QStringLiteral("added"), binary ? 0 : parts.at(0).toInt()},
                                     {QStringLiteral("removed"), binary ? 0 : parts.at(1).toInt()}, {QStringLiteral("binary"), binary}});
        }
    }
    QVariantMap result{
        {QStringLiteral("files"), files},
        {QStringLiteral("fileCount"), files.size()},
        {QStringLiteral("added"), added},
        {QStringLiteral("removed"), removed},
    };
    if (input.value(QStringLiteral("statOnly")).toBool() || files.isEmpty()) {
        return withScope(result, scope);
    }
    // --no-renames: a file moved across the Library's edge shows as added or
    // deleted here, never with the path it had outside.
    const QString patch = git(scope, base + QStringList{QStringLiteral("-U3"), QStringLiteral("--no-renames")} + pathspec, 60000);
    const int budget = std::clamp(context.resultBudgetChars - 2000, 2000, 30000);
    static const QRegularExpression header(QStringLiteral(R"(^diff --git a/(.+?) b/(.+)$)"), QRegularExpression::MultilineOption);
    QString shown;
    QStringList left;
    const QStringList perFile = patch.split(QStringLiteral("\ndiff --git "));
    for (int index = 0; index < perFile.size(); ++index) {
        const QString piece = index == 0 ? perFile.at(index) : QStringLiteral("diff --git ") + perFile.at(index);
        if (piece.trimmed().isEmpty()) {
            continue;
        }
        const QRegularExpressionMatch match = header.match(piece);
        // Defence in depth: a file Git placed outside the Library is dropped.
        if (!match.hasMatch() || !libraryRelative(match.captured(1)) || !libraryRelative(match.captured(2))) {
            continue;
        }
        if (shown.size() + piece.size() + 1 <= budget) {
            shown += piece + (piece.endsWith(QLatin1Char('\n')) ? QString() : QStringLiteral("\n"));
        } else {
            // Whole files only, in order, until the budget: a cut hunk misleads.
            left.append(match.captured(1));
        }
    }
    result.insert(QStringLiteral("patch"), shown);
    if (!left.isEmpty()) {
        result.insert(QStringLiteral("omittedFiles"), left);
        result.insert(QStringLiteral("next"), QStringLiteral("The patch was too long to show whole; call git_diff again with paths set to the omitted files you need."));
    }
    return withScope(result, scope);
}

QVariantMap parseLog(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("ref"), QStringLiteral("path"), QStringLiteral("limit")});
    return {
        {QStringLiteral("ref"), refField(map, QStringLiteral("ref"))},
        {QStringLiteral("path"), relativePath(stringField(map, QStringLiteral("path"), 0, 500, true), QStringLiteral("path"))},
        {QStringLiteral("limit"), intField(map, QStringLiteral("limit"), 1, 100)},
    };
}

QVariantMap gitLog(const QVariantMap &input, Context &context)
{
    const GitWorktrees::Scope scope = gitScope(context);
    // Only commits that change the Library's folder; their subject lines
    // are shown (commit-level text written for the change), never what they
    // changed elsewhere.
    QStringList arguments{QStringLiteral("log"), QStringLiteral("--no-color"), QStringLiteral("-n"), QString::number(input.value(QStringLiteral("limit")).toInt()),
                          QStringLiteral("--format=%H%x1f%an%x1f%aI%x1f%s")};
    if (!input.value(QStringLiteral("ref")).toString().isEmpty()) {
        arguments.append(input.value(QStringLiteral("ref")).toString());
    }
    arguments.append(QStringLiteral("--"));
    const QString path = input.value(QStringLiteral("path")).toString();
    arguments.append(scope.pathspec(path.isEmpty() ? QStringList() : QStringList{path}));
    QVariantList commits;
    for (const QString &line : git(scope, arguments).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QStringList parts = line.split(QChar(0x1f));
        if (parts.size() == 4) {
            commits.append(QVariantMap{{QStringLiteral("commit"), parts.at(0).left(12)}, {QStringLiteral("author"), parts.at(1)},
                                       {QStringLiteral("date"), parts.at(2)}, {QStringLiteral("subject"), parts.at(3).left(300)}});
        }
    }
    return withScope({{QStringLiteral("commits"), commits}}, scope);
}

QVariantMap parseShow(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("ref"), QStringLiteral("path"), QStringLiteral("startLine"), QStringLiteral("endLine")});
    QString ref = refField(map, QStringLiteral("ref"));
    if (ref.isEmpty()) {
        invalid(QStringLiteral("ref"), QStringLiteral("Give a commit, branch or tag, like HEAD."));
    }
    return {
        {QStringLiteral("ref"), ref},
        {QStringLiteral("path"), relativePath(stringField(map, QStringLiteral("path"), 0, 500, true), QStringLiteral("path"))},
        {QStringLiteral("startLine"), intField(map, QStringLiteral("startLine"), 0, 10000000)},
        {QStringLiteral("endLine"), intField(map, QStringLiteral("endLine"), 0, 10000000)},
    };
}

QVariantMap gitShow(const QVariantMap &input, Context &context)
{
    const GitWorktrees::Scope scope = gitScope(context);
    const QString ref = input.value(QStringLiteral("ref")).toString();
    const QString path = input.value(QStringLiteral("path")).toString();
    const int budget = std::clamp(context.resultBudgetChars - 2000, 2000, 30000);
    if (path.isEmpty()) {
        QStringList pathspec{QStringLiteral("--")};
        pathspec += scope.pathspec();
        if (!scope.wholeRepository()) {
            // A commit that changes nothing in the Library isn't the
            // Library's to show, message included.
            const QString touched = git(scope, QStringList{QStringLiteral("diff-tree"), QStringLiteral("-r"), QStringLiteral("-m"), QStringLiteral("--root"),
                                                           QStringLiteral("--no-commit-id"), QStringLiteral("--name-only"), ref} + pathspec).trimmed();
            if (touched.isEmpty()) {
                throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("That commit changes nothing in this Library's folder (%1), so it isn't shown.").arg(scope.prefix),
                                {{QStringLiteral("hint"), QStringLiteral("git_log lists the commits that change this Library.")}});
            }
        }
        QStringList arguments{QStringLiteral("show"), QStringLiteral("--no-color"), QStringLiteral("--stat"), QStringLiteral("--no-renames"), QStringLiteral("--format=%H%n%an <%ae>%n%aI%n%n%B")};
        arguments += scope.relativeOption();
        arguments.append(ref);
        const QString header = git(scope, arguments + pathspec);
        return withScope({{QStringLiteral("ref"), ref}, {QStringLiteral("commit"), header.left(budget)}, {QStringLiteral("truncated"), header.size() > budget}}, scope);
    }
    // Relative to the Library, which may be below the repository's top.
    const QString full = scope.wholeRepository() ? path : scope.prefix + QLatin1Char('/') + path;
    const QStringList lines = git(scope, {QStringLiteral("show"), ref + QLatin1Char(':') + full}).split(QLatin1Char('\n'));
    const int first = std::max(1, input.value(QStringLiteral("startLine")).toInt());
    const int requestedLast = input.value(QStringLiteral("endLine")).toInt();
    const int last = std::min<int>(lines.size(), requestedLast > 0 ? requestedLast : int(lines.size()));
    QString text;
    int shownLast = first - 1;
    for (int line = first; line <= last; ++line) {
        const QString next = QStringLiteral("%1: %2\n").arg(line).arg(lines.at(line - 1));
        if (text.size() + next.size() > budget) {
            break;
        }
        text += next;
        shownLast = line;
    }
    QVariantMap result{{QStringLiteral("ref"), ref}, {QStringLiteral("path"), path}, {QStringLiteral("startLine"), first},
                       {QStringLiteral("endLine"), shownLast}, {QStringLiteral("totalLines"), lines.size()}, {QStringLiteral("text"), text}};
    if (shownLast < last) {
        result.insert(QStringLiteral("next"), QStringLiteral("More lines: call again with startLine %1.").arg(shownLast + 1));
    }
    return result;
}

QVariantMap noSummary(const QVariantMap &)
{
    return {};
}

QList<Definition> executionTools()
{
    using AITools::executeMode;
    using AITools::gitMode;
    using AITools::localExecutionPermission;
    using AITools::readOnlyPermission;

    QList<Definition> tools;
    tools.append({
        QStringLiteral("project_commands"), QStringLiteral("List Project Commands"),
        QStringLiteral("The build, test and lint commands this project declares (package.json scripts, CMake, Make, Cargo, Go, pytest), "
                       "each as the argv to pass to run_command, and whether commands are sandboxed here."),
        readOnlyPermission, executeMode, objectSchema({}, {}), parseNothing, projectCommands,
        noSummary,
        [](const QVariantMap &output) { return QVariantMap{{QStringLiteral("count"), output.value(QStringLiteral("commands")).toList().size()}}; },
    });
    tools.append({
        QStringLiteral("run_command"), QStringLiteral("Run Command"),
        QStringLiteral("Run one program in the Library's folder: build, test, lint or a project script. argv is the program and its "
                       "arguments, no shell (no pipes, &&, or globs). cwd: a folder inside the Library, \"\" for its root. Waits up to "
                       "waitSeconds, then returns the job: status, exit code, the first errors with file and line, test counts and the "
                       "last lines. The full log stays in the job: read it with job_output. Never runs git (use git_*)."),
        localExecutionPermission, executeMode,
        objectSchema({
            {QStringLiteral("argv"), stringArraySchema(64, 2000, QStringLiteral("Program, then arguments."))},
            {QStringLiteral("cwd"), stringSchema(0, 500, QStringLiteral("Folder inside the Library; \"\" = root."))},
            {QStringLiteral("kind"), enumSchema({QStringLiteral("command"), QStringLiteral("build"), QStringLiteral("test"), QStringLiteral("lint")})},
            {QStringLiteral("timeoutSeconds"), integerSchema(1, 3600)},
            {QStringLiteral("waitSeconds"), integerSchema(0, 600)},
            {QStringLiteral("network"), booleanSchema(QStringLiteral("Asks for the network (installing packages). Usually false. Refused unless the person allowed Network for commands."))},
        }, runKeys()),
        parseRun, runCommand,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("argv"), QStringLiteral("cwd"), QStringLiteral("kind"), QStringLiteral("network")}); },
        jobSummary,
    });
    tools.append({
        QStringLiteral("job_wait"), QStringLiteral("Wait for Job"),
        QStringLiteral("Wait up to waitSeconds for a job run_command started, then return it as run_command does. Returns as soon as the job ends."),
        readOnlyPermission, executeMode,
        objectSchema({{QStringLiteral("jobId"), stringSchema(1, 80)}, {QStringLiteral("waitSeconds"), integerSchema(0, 600)}},
                     {QStringLiteral("jobId"), QStringLiteral("waitSeconds")}),
        parseWait, jobWait, [](const QVariantMap &input) { return pick(input, {QStringLiteral("jobId"), QStringLiteral("waitSeconds")}); }, jobSummary,
    });
    tools.append({
        QStringLiteral("job_output"), QStringLiteral("Read Job Output"),
        QStringLiteral("Lines of a job's log: from startLine for lineCount lines, or the lines containing pattern (any case) with context "
                       "lines around each. Use it to see more of an error run_command summarised."),
        readOnlyPermission, executeMode,
        objectSchema({
            {QStringLiteral("jobId"), stringSchema(1, 80)},
            {QStringLiteral("startLine"), integerSchema(0, 100000000)},
            {QStringLiteral("lineCount"), integerSchema(0, 400)},
            {QStringLiteral("pattern"), stringSchema(0, 200, QStringLiteral("Plain text to find; \"\" for a line range."))},
            {QStringLiteral("context"), integerSchema(0, 20)},
        }, {QStringLiteral("jobId"), QStringLiteral("startLine"), QStringLiteral("lineCount"), QStringLiteral("pattern"), QStringLiteral("context")}),
        parseOutput, jobOutput,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("jobId"), QStringLiteral("startLine"), QStringLiteral("lineCount"), QStringLiteral("pattern")}); },
        [](const QVariantMap &output) { return QVariantMap{{QStringLiteral("lines"), output.value(QStringLiteral("lines")).toList().size()}, {QStringLiteral("totalLines"), output.value(QStringLiteral("totalLines"))}}; },
    });
    tools.append({
        QStringLiteral("job_cancel"), QStringLiteral("Cancel Job"),
        QStringLiteral("Stop a running job and everything it started."),
        localExecutionPermission, executeMode,
        objectSchema({{QStringLiteral("jobId"), stringSchema(1, 80)}}, {QStringLiteral("jobId")}),
        parseJobId, jobCancel, [](const QVariantMap &input) { return pick(input, {QStringLiteral("jobId")}); }, jobSummary,
    });
    tools.append({
        QStringLiteral("job_show"), QStringLiteral("Show Job"),
        QStringLiteral("Show this conversation's last command (or jobId): target log gives its status and last lines; first_error "
                       "opens its first error with a file and line in the editor. kind picks the last build or test."),
        readOnlyPermission, executeMode,
        objectSchema({{QStringLiteral("target"), enumSchema({QStringLiteral("log"), QStringLiteral("first_error")})},
                      {QStringLiteral("kind"), enumSchema({QString(), QStringLiteral("build"), QStringLiteral("test")})},
                      {QStringLiteral("jobId"), stringSchema(0, 80, QStringLiteral("\"\" for the latest."))}},
                     {QStringLiteral("target"), QStringLiteral("kind"), QStringLiteral("jobId")}),
        parseJobShow, jobShow, [](const QVariantMap &input) { return input; }, jobSummary,
    });
    tools.append({
        QStringLiteral("git_status"), QStringLiteral("Git Status"),
        QStringLiteral("The Library's Git branch, upstream, ahead/behind counts and changed files."),
        readOnlyPermission, gitMode, objectSchema({}, {}), parseNothing, gitStatus, noSummary,
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("branch"), QStringLiteral("changeCount"), QStringLiteral("dirty")}); },
    });
    tools.append({
        QStringLiteral("git_diff"), QStringLiteral("Git Diff"),
        QStringLiteral("Changed files with added/removed line counts, and the patch. base: \"\" compares the working tree with the index "
                       "(staged: true compares the index with HEAD); a branch, tag or commit compares the working tree with it. paths: "
                       "limit to these files or folders. statOnly: counts without the patch."),
        readOnlyPermission, gitMode,
        objectSchema({
            {QStringLiteral("base"), stringSchema(0, 200, QStringLiteral("\"\", or a branch, tag or commit."))},
            {QStringLiteral("paths"), stringArraySchema(40, 500)},
            {QStringLiteral("staged"), booleanSchema()},
            {QStringLiteral("statOnly"), booleanSchema()},
        }, {QStringLiteral("base"), QStringLiteral("paths"), QStringLiteral("staged"), QStringLiteral("statOnly")}),
        parseDiff, gitDiff, [](const QVariantMap &input) { return pick(input, {QStringLiteral("base"), QStringLiteral("paths"), QStringLiteral("staged")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("fileCount"), QStringLiteral("added"), QStringLiteral("removed")}); },
    });
    tools.append({
        QStringLiteral("git_log"), QStringLiteral("Git Log"),
        QStringLiteral("Recent commits (hash, author, date, subject), newest first. ref: \"\" for the current branch. path: only commits touching it."),
        readOnlyPermission, gitMode,
        objectSchema({{QStringLiteral("ref"), stringSchema(0, 200)}, {QStringLiteral("path"), stringSchema(0, 500)}, {QStringLiteral("limit"), integerSchema(1, 100)}},
                     {QStringLiteral("ref"), QStringLiteral("path"), QStringLiteral("limit")}),
        parseLog, gitLog, [](const QVariantMap &input) { return pick(input, {QStringLiteral("ref"), QStringLiteral("path"), QStringLiteral("limit")}); },
        [](const QVariantMap &output) { return QVariantMap{{QStringLiteral("commits"), output.value(QStringLiteral("commits")).toList().size()}}; },
    });
    tools.append({
        QStringLiteral("git_show"), QStringLiteral("Git Show"),
        QStringLiteral("A commit's message and changed files (path \"\"), or a file as it was at ref, by line range (endLine 0 = to the end)."),
        readOnlyPermission, gitMode,
        objectSchema({{QStringLiteral("ref"), stringSchema(1, 200)}, {QStringLiteral("path"), stringSchema(0, 500)}, {QStringLiteral("startLine"), integerSchema(0, 10000000)},
                      {QStringLiteral("endLine"), integerSchema(0, 10000000)}},
                     {QStringLiteral("ref"), QStringLiteral("path"), QStringLiteral("startLine"), QStringLiteral("endLine")}),
        parseShow, gitShow, [](const QVariantMap &input) { return pick(input, {QStringLiteral("ref"), QStringLiteral("path")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("ref"), QStringLiteral("path"), QStringLiteral("endLine")}); },
    });

    AITools::applyTraits(tools, {
        {QStringLiteral("project_commands"), AITools::Traits{.family = QStringLiteral("execute"), .useWhen = QStringLiteral("Find out how to build or test this project."), .avoidWhen = QStringLiteral("You already know the command."), .example = QStringLiteral("{}"), .latency = QStringLiteral("fast"), .core = true, .lead = true}},
        {QStringLiteral("run_command"), AITools::Traits{.family = QStringLiteral("execute"), .useWhen = QStringLiteral("Build, test, lint or run a project script and see the real result."), .avoidWhen = QStringLiteral("Reading or searching files: the Library tools are faster. Git: git_status, git_diff."), .example = QStringLiteral("{\"argv\":[\"npm\",\"test\"],\"cwd\":\"\",\"kind\":\"test\",\"timeoutSeconds\":600,\"waitSeconds\":120,\"network\":false}"), .sideEffects = QStringLiteral("process"), .concurrency = QStringLiteral("serial"), .latency = QStringLiteral("slow"), .idempotent = false, .core = true, .undo = QStringLiteral("None: commands aren't undone"), .lead = true}},
        {QStringLiteral("job_wait"), AITools::Traits{.family = QStringLiteral("execute"), .useWhen = QStringLiteral("A command is still running and you need its result."), .avoidWhen = QStringLiteral("The job already ended: its result is in hand."), .example = QStringLiteral("{\"jobId\":\"<id from run_command>\",\"waitSeconds\":120}"), .latency = QStringLiteral("slow"), .core = true}},
        {QStringLiteral("job_output"), AITools::Traits{.family = QStringLiteral("execute"), .useWhen = QStringLiteral("See more of a failed command's log than the summary showed."), .avoidWhen = QStringLiteral("The summary's errors and tail already answer it."), .example = QStringLiteral("{\"jobId\":\"<id>\",\"startLine\":0,\"lineCount\":0,\"pattern\":\"error\",\"context\":3}")}},
        {QStringLiteral("job_cancel"), AITools::Traits{.family = QStringLiteral("execute"), .useWhen = QStringLiteral("Stop a command that hangs or is no longer needed."), .example = QStringLiteral("{\"jobId\":\"<id>\"}"), .sideEffects = QStringLiteral("process")}},
        {QStringLiteral("job_show"), AITools::Traits{.family = QStringLiteral("execute"), .useWhen = QStringLiteral("The person asks to see the last build or test log, or to go to the first error."), .avoidWhen = QStringLiteral("Reading a specific part of a log: job_output."), .example = QStringLiteral("{\"target\":\"first_error\",\"kind\":\"build\",\"jobId\":\"\"}"), .sideEffects = QStringLiteral("workspace"), .latency = QStringLiteral("fast")}},
        {QStringLiteral("git_status"), AITools::Traits{.family = QStringLiteral("git"), .useWhen = QStringLiteral("See the branch and which files changed."), .example = QStringLiteral("{}"), .latency = QStringLiteral("fast"), .core = true, .lead = true}},
        {QStringLiteral("git_diff"), AITools::Traits{.family = QStringLiteral("git"), .useWhen = QStringLiteral("Review what changed, before or after an edit or for a review."), .avoidWhen = QStringLiteral("Reading a whole current file: read_file_range."), .example = QStringLiteral("{\"base\":\"\",\"paths\":[],\"staged\":false,\"statOnly\":false}"), .latency = QStringLiteral("fast"), .core = true, .lead = true}},
        {QStringLiteral("git_log"), AITools::Traits{.family = QStringLiteral("git"), .useWhen = QStringLiteral("Find recent commits, or who changed a file and when."), .example = QStringLiteral("{\"ref\":\"\",\"path\":\"\",\"limit\":10}"), .latency = QStringLiteral("fast")}},
        {QStringLiteral("git_show"), AITools::Traits{.family = QStringLiteral("git"), .useWhen = QStringLiteral("Read a commit, or a file as it was before a change."), .example = QStringLiteral("{\"ref\":\"HEAD\",\"path\":\"\",\"startLine\":0,\"endLine\":0}"), .latency = QStringLiteral("fast")}},
    });
    return tools;
}
}

QVariantMap compact(const QVariantMap &job)
{
    return compactJob(job);
}

void registerExecutionTools()
{
    AITools::registerToolFamily(executionTools);
}
}
