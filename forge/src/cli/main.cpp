// archivist-forge-cli: Forge's structured interface for people, scripts and
// AI agents (FORGE.md#command-line). Every command prints JSON with --json
// (the default when output isn't a terminal): {ok, result} or {ok: false,
// error: {category, message, hint}}. The same Forge::Service backs the
// window, so the rules are the same everywhere.
//
//   archivist-forge-cli status
//   archivist-forge-cli build pr:218 --channel experimental
//   archivist-forge-cli op <operation> --wait
//   archivist-forge-cli agent < request.json     (agents: one JSON request)

#include "Core/forge_service.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QTextStream>
#include <QThread>

#include <cstdio>

#ifdef Q_OS_WIN
#include <io.h>
#define isatty _isatty
#define fileno _fileno
#else
#include <unistd.h>
#endif

namespace
{
bool interactive()
{
    return isatty(fileno(stdin)) && isatty(fileno(stdout));
}

void print(const QJsonObject &object, bool json)
{
    if (json) {
        fputs(QJsonDocument(object).toJson(QJsonDocument::Indented).constData(), stdout);
        return;
    }
    QTextStream out(stdout);
    if (!object.value(QStringLiteral("ok")).toBool()) {
        const QJsonObject e = object.value(QStringLiteral("error")).toObject();
        out << "Error (" << e.value(QStringLiteral("category")).toString() << "): " << e.value(QStringLiteral("message")).toString() << "\n";
        if (!e.value(QStringLiteral("hint")).toString().isEmpty()) {
            out << "  " << e.value(QStringLiteral("hint")).toString() << "\n";
        }
        return;
    }
    const QJsonValue result = object.value(QStringLiteral("result"));
    if (result.isObject() && result.toObject().contains(QStringLiteral("text"))) {
        out << result.toObject().value(QStringLiteral("text")).toString() << "\n";
        return;
    }
    out << QJsonDocument(result.isArray() ? QJsonDocument(result.toArray()) : QJsonDocument(result.toObject())).toJson(QJsonDocument::Indented);
}

int exitCode(const QJsonObject &response)
{
    if (response.value(QStringLiteral("ok")).toBool()) {
        return 0;
    }
    const QString category = response.value(QStringLiteral("error")).toObject().value(QStringLiteral("category")).toString();
    if (category == Forge::Errors::invalidArgument) {
        return 2;
    }
    if (category == Forge::Errors::approvalRequired) {
        return 4;
    }
    if (category == Forge::Errors::unauthorized) {
        return 5;
    }
    return 1;
}

// A person confirms at the terminal by typing the id they are approving.
bool confirm(const QString &what, const QString &token)
{
    if (!interactive()) {
        return false;
    }
    QTextStream out(stdout);
    QTextStream in(stdin);
    out << what << "\nType " << token << " to confirm: " << Qt::flush;
    return in.readLine().trimmed() == token;
}

QJsonObject waitFor(Forge::Service &service, const QString &id, int timeoutSeconds)
{
    for (int waited = 0;; ++waited) {
        QJsonObject op = service.operation(id);
        const QJsonObject result = op.value(QStringLiteral("result")).toObject();
        if (!op.value(QStringLiteral("ok")).toBool() || result.value(QStringLiteral("finished")).toBool() || waited >= timeoutSeconds) {
            if (op.value(QStringLiteral("ok")).toBool() && !result.value(QStringLiteral("finished")).toBool()) {
                op.insert(QStringLiteral("timedOut"), true);
            }
            return op;
        }
        QThread::sleep(1);
    }
}

QString value(const QStringList &args, const QString &flag, const QString &fallback = {})
{
    const int index = args.indexOf(flag);
    return index >= 0 && index + 1 < args.size() ? args.at(index + 1) : fallback;
}

// Positional arguments after the command, skipping flags and their values.
QStringList positional(const QStringList &args)
{
    static const QStringList withValue = {QStringLiteral("--channel"), QStringLiteral("--label"), QStringLiteral("--reason"), QStringLiteral("--bytes"),
                                          QStringLiteral("--timeout"), QStringLiteral("--agent"), QStringLiteral("--home"), QStringLiteral("--set"),
                                          QStringLiteral("--repository")};
    QStringList out;
    for (int i = 0; i < args.size(); ++i) {
        if (withValue.contains(args[i])) {
            ++i;
        } else if (!args[i].startsWith(QStringLiteral("--"))) {
            out.append(args[i]);
        }
    }
    return out;
}

QJsonObject runAgentRequest(Forge::Service &service, const QJsonObject &request)
{
    const QString op = request.value(QStringLiteral("op")).toString();
    const QString id = request.value(QStringLiteral("id")).toString();
    if (op == QLatin1String("capabilities")) return service.capabilities();
    if (op == QLatin1String("status")) return service.status();
    if (op == QLatin1String("list")) return service.installations();
    if (op == QLatin1String("inspect")) return service.installation(id);
    if (op == QLatin1String("sources")) return service.sources(request.value(QStringLiteral("filter")).toString());
    if (op == QLatin1String("resolve")) return service.resolveSource(request.value(QStringLiteral("spec")).toString());
    if (op == QLatin1String("build")) {
        return service.build(request.value(QStringLiteral("spec")).toString(), request.value(QStringLiteral("channel")).toString(Forge::channelExperimental),
                             request.value(QStringLiteral("label")).toString(), request.value(QStringLiteral("verify")).toBool(true));
    }
    if (op == QLatin1String("operation")) {
        return request.value(QStringLiteral("wait")).toBool() ? waitFor(service, id, qBound(1, request.value(QStringLiteral("timeout")).toInt(600), 7200))
                                                              : service.operation(id);
    }
    if (op == QLatin1String("log")) return service.operationLog(id, request.value(QStringLiteral("bytes")).toInt(16384));
    if (op == QLatin1String("cancel")) return service.cancel(id);
    if (op == QLatin1String("launch")) return service.launch(id);
    if (op == QLatin1String("stop")) return service.stop(id);
    if (op == QLatin1String("verify")) return service.verify(id, request.value(QStringLiteral("lab")).toBool(true));
    if (op == QLatin1String("compare")) return service.compare(id, request.value(QStringLiteral("baseline")).toString());
    if (op == QLatin1String("diagnostics")) return service.diagnostics(id);
    if (op == QLatin1String("promote")) return service.promote(id, false, false, request.value(QStringLiteral("reason")).toString());
    if (op == QLatin1String("rollback")) return service.rollback(id, false, false, request.value(QStringLiteral("reason")).toString());
    if (op == QLatin1String("recover")) return service.recover(request.value(QStringLiteral("operation")).toString());
    if (op == QLatin1String("cleanup-plan")) return service.cleanupPlan();
    if (op == QLatin1String("cleanup")) return service.cleanup(request.value(QStringLiteral("items")).toArray());
    if (op == QLatin1String("approve") || op == QLatin1String("reject")) {
        return Forge::Service::failure({Forge::Errors::unauthorized, QStringLiteral("Agents can't approve or reject requests; a person does, in Forge.")});
    }
    if (op == QLatin1String("settings") || op == QLatin1String("import")) {
        return Forge::Service::failure({Forge::Errors::unauthorized, QStringLiteral("Agents can't change Forge's settings or import data.")});
    }
    return Forge::Service::failure({Forge::Errors::invalidArgument, QStringLiteral("Unknown operation \"%1\". Ask for \"capabilities\".").arg(op)});
}

void usage()
{
    fputs("archivist-forge-cli: build, install, verify, promote and recover Archivist.\n\n"
          "  status | list | inspect <id> | sources [text] | fetch | resolve <spec>\n"
          "  build <spec> [--channel experimental|preview] [--label name] [--no-verify] [--clean-only]\n"
          "  ops | op <operation> [--wait [--timeout s]] | log <operation> [--bytes n] | cancel <operation>\n"
          "  launch <id> | stop <id> | verify <id> [--no-lab] | compare <id> [baseline] | diagnostics <id>\n"
          "  promote <id> [--stop-stable] [--launch] | rollback [id] [--stop-stable] [--launch] | recover [operation]\n"
          "  approvals | approve <request> | reject <request> | import <archivist.db> [--replace]\n"
          "  storage | cleanup-plan | cleanup <item> ... | remove <id> | pin <id> | unpin <id>\n"
          "  settings [--set key=value ...] | init --repository <checkout> | capabilities\n"
          "  agent            read one JSON request on stdin, as an agent: {\"op\": \"build\", \"spec\": \"pr:12\"}\n\n"
          "  spec: main | branch:<name> | remote:<name> | pr:<number> | commit:<sha> | worktree:<path>\n"
          "  --json prints JSON (default when not a terminal); --agent <name> acts as an agent.\n",
          stdout);
}
} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("Archivist Forge"));
    QCoreApplication::setOrganizationName(QStringLiteral("Archivist"));
    QStringList args = app.arguments().mid(1);
    const bool json = args.removeAll(QStringLiteral("--json")) > 0 || !interactive();
    const QString home = value(args, QStringLiteral("--home"), Forge::Home::defaultRoot());
    if (args.isEmpty() || args.first() == QLatin1String("help") || args.first() == QLatin1String("--help")) {
        usage();
        return args.isEmpty() ? 2 : 0;
    }
    const QString command = args.takeFirst();

    if (command == QLatin1String("worker")) {
        Forge::Worker worker{Forge::Home(home), args.value(0)};
        return worker.run();
    }

    // Who is asking. Agents say so (or are told to by their environment);
    // the rules then follow from it, not from anything they write.
    Forge::Actor actor;
    const QString envActor = qEnvironmentVariable("ARCHIVIST_FORGE_ACTOR");
    if (command == QLatin1String("agent") || args.contains(QStringLiteral("--agent")) || envActor.startsWith(QStringLiteral("agent"))) {
        actor.kind = QStringLiteral("agent");
        actor.name = value(args, QStringLiteral("--agent"), envActor.section(QLatin1Char(':'), 1));
        if (actor.name.isEmpty()) {
            actor.name = QStringLiteral("agent");
        }
    } else {
        actor.name = qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME", QStringLiteral("person")));
    }
    Forge::Service service{Forge::Home(home), actor};
    const QStringList pos = positional(args);
    const QString first = pos.value(0);
    QJsonObject response;

    if (command == QLatin1String("agent")) {
        QFile input;
        if (!input.open(stdin, QIODevice::ReadOnly)) {
            response = Forge::Service::failure({Forge::Errors::invalidArgument, QStringLiteral("Cannot read agent request.")});
            print(response, true);
            return exitCode(response);
        }
        const QJsonDocument request = QJsonDocument::fromJson(input.readAll());
        response = request.isObject() ? runAgentRequest(service, request.object())
                                      : Forge::Service::failure({Forge::Errors::invalidArgument, QStringLiteral("Send one JSON object on stdin.")});
        print(response, true);
        return exitCode(response);
    }

    if (command == QLatin1String("status")) response = service.status();
    else if (command == QLatin1String("list")) response = service.installations();
    else if (command == QLatin1String("inspect")) response = service.installation(first);
    else if (command == QLatin1String("sources")) response = service.sources(first);
    else if (command == QLatin1String("fetch")) response = service.fetchSources();
    else if (command == QLatin1String("resolve")) response = service.resolveSource(first);
    else if (command == QLatin1String("build")) {
        response = service.build(first, value(args, QStringLiteral("--channel"), Forge::channelExperimental), value(args, QStringLiteral("--label")),
                                 !args.contains(QStringLiteral("--no-verify")), !args.contains(QStringLiteral("--clean-only")));
    } else if (command == QLatin1String("ops")) response = service.operations(40);
    else if (command == QLatin1String("op")) {
        response = args.contains(QStringLiteral("--wait")) ? waitFor(service, first, value(args, QStringLiteral("--timeout"), QStringLiteral("3600")).toInt())
                                                           : service.operation(first);
    } else if (command == QLatin1String("log")) response = service.operationLog(first, value(args, QStringLiteral("--bytes"), QStringLiteral("65536")).toLongLong());
    else if (command == QLatin1String("cancel")) response = service.cancel(first);
    else if (command == QLatin1String("launch")) response = service.launch(first);
    else if (command == QLatin1String("stop")) response = service.stop(first);
    else if (command == QLatin1String("verify")) response = service.verify(first, !args.contains(QStringLiteral("--no-lab")));
    else if (command == QLatin1String("compare")) response = service.compare(first, pos.value(1));
    else if (command == QLatin1String("diagnostics")) response = service.diagnostics(first);
    else if (command == QLatin1String("storage")) response = service.storage(true);
    else if (command == QLatin1String("cleanup-plan")) response = service.cleanupPlan();
    else if (command == QLatin1String("cleanup")) response = service.cleanup(QJsonArray::fromStringList(pos));
    else if (command == QLatin1String("remove")) response = service.remove(first);
    else if (command == QLatin1String("pin") || command == QLatin1String("unpin")) response = service.setPinned(first, command == QLatin1String("pin"));
    else if (command == QLatin1String("approvals")) response = service.approvals();
    else if (command == QLatin1String("capabilities")) response = service.capabilities();
    else if (command == QLatin1String("promote") || command == QLatin1String("rollback") || command == QLatin1String("recover")
             || command == QLatin1String("import")) {
        // A person at a terminal confirms; anything else becomes a request
        // a person approves in the Forge window.
        const bool stopStable = args.contains(QStringLiteral("--stop-stable"));
        const bool launchAfter = args.contains(QStringLiteral("--launch"));
        // rollback and recover need no id: Forge picks the previous Stable or
        // the one interrupted change, and the person types the command name.
        const QString token = first.isEmpty() ? command : first.section(QLatin1Char('/'), -1).left(24);
        const QString subject = first.isEmpty() ? (command == QLatin1String("rollback") ? QStringLiteral("to the previous Stable") : QStringLiteral("the interrupted change")) : first;
        if (actor.agent() || !confirm(QStringLiteral("%1 %2: this changes Stable.").arg(command, subject), token)) {
            if (command == QLatin1String("import") && !actor.agent()) {
                response = Forge::Service::failure({Forge::Errors::approvalRequired, QStringLiteral("Import needs your confirmation at an interactive terminal or in the Forge window.")});
            } else {
                Forge::Actor requester = actor;
                requester.kind = QStringLiteral("agent"); // a request, not an approval
                Forge::Service requests{Forge::Home(home), requester};
                response = command == QLatin1String("promote") ? requests.promote(first, stopStable, launchAfter, value(args, QStringLiteral("--reason")))
                         : command == QLatin1String("rollback") ? requests.rollback(first, stopStable, launchAfter, value(args, QStringLiteral("--reason")))
                                                                : requests.recover(first);
            }
        } else {
            response = command == QLatin1String("promote") ? service.promote(first, stopStable, launchAfter, value(args, QStringLiteral("--reason")))
                     : command == QLatin1String("rollback") ? service.rollback(first, stopStable, launchAfter, value(args, QStringLiteral("--reason")))
                     : command == QLatin1String("recover")  ? service.recover(first)
                                                            : service.importDevelopmentData(first, args.contains(QStringLiteral("--replace")));
        }
    } else if (command == QLatin1String("approve") || command == QLatin1String("reject")) {
        const bool approve = command == QLatin1String("approve");
        const bool confirmed = !actor.agent() && confirm(QStringLiteral("%1 request %2.").arg(approve ? QStringLiteral("Approve") : QStringLiteral("Reject"), first), first);
        response = service.decide(first, approve, confirmed);
    } else if (command == QLatin1String("settings")) {
        QJsonObject changes;
        for (int i = 0; i < args.size(); ++i) {
            if (args[i] == QLatin1String("--set") && i + 1 < args.size()) {
                const QString pair = args[++i];
                const QString key = pair.section(QLatin1Char('='), 0, 0);
                const QString v = pair.section(QLatin1Char('='), 1);
                if (key.contains(QLatin1Char('.'))) {
                    QJsonObject group = changes.value(key.section(QLatin1Char('.'), 0, 0)).toObject();
                    bool numeric = false;
                    const int n = v.toInt(&numeric);
                    group.insert(key.section(QLatin1Char('.'), 1), numeric ? QJsonValue(n) : QJsonValue(v));
                    changes.insert(key.section(QLatin1Char('.'), 0, 0), group);
                } else {
                    changes.insert(key, v == QLatin1String("true") ? QJsonValue(true) : v == QLatin1String("false") ? QJsonValue(false) : QJsonValue(v));
                }
            }
        }
        response = changes.isEmpty() ? service.settings() : service.updateSettings(changes);
    } else if (command == QLatin1String("init")) {
        // First run from a terminal: the checkout, and the build settings
        // this shell has (Qt prefix, toolchain), so builds started from the
        // window later find the same tools.
        QJsonObject buildEnvironment;
        for (const QString &name : {QStringLiteral("ARCHIVIST_QT_PREFIX"), QStringLiteral("CMAKE_TOOLCHAIN_FILE"), QStringLiteral("CMAKE_PREFIX_PATH"),
                                    QStringLiteral("ARCHIVIST_COMPILER_LAUNCHER"), QStringLiteral("VCPKG_ROOT"), QStringLiteral("PATH")}) {
            if (!qEnvironmentVariableIsEmpty(name.toLatin1().constData())) {
                buildEnvironment.insert(name, qEnvironmentVariable(name.toLatin1().constData()));
            }
        }
        response = service.updateSettings({{QStringLiteral("repository"), value(args, QStringLiteral("--repository"), first)},
                                           {QStringLiteral("buildEnvironment"), buildEnvironment}});
    } else {
        usage();
        return 2;
    }
    print(response, json);
    return exitCode(response);
}
