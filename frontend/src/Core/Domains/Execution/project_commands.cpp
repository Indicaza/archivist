#include "project_commands.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVariantMap>

namespace ProjectCommands
{
namespace
{
QString kindOf(const QString &name)
{
    const QString lower = name.toLower();
    if (lower.contains(QStringLiteral("test")) || lower.startsWith(QStringLiteral("check")) || lower.contains(QStringLiteral("verify"))) {
        return QStringLiteral("test");
    }
    if (lower.contains(QStringLiteral("lint")) || lower.contains(QStringLiteral("format")) || lower.contains(QStringLiteral("typecheck"))) {
        return QStringLiteral("lint");
    }
    if (lower.contains(QStringLiteral("build")) || lower.contains(QStringLiteral("compile"))) {
        return QStringLiteral("build");
    }
    return QStringLiteral("run");
}

QVariantMap command(const QString &id, const QStringList &argv, const QString &kind, const QString &source)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("argv"), argv}, {QStringLiteral("kind"), kind}, {QStringLiteral("source"), source}};
}
}

QVariantList detect(const QString &root)
{
    QVariantList result;
    const QDir dir(root);
    QFile package(dir.filePath(QStringLiteral("package.json")));
    if (package.open(QIODevice::ReadOnly) && package.size() < 1024 * 1024) {
        const QJsonObject scripts = QJsonDocument::fromJson(package.readAll()).object().value(QStringLiteral("scripts")).toObject();
        for (auto it = scripts.begin(); it != scripts.end() && result.size() < 60; ++it) {
            // Long-running servers and watchers aren't something to wait on.
            const QString script = it.value().toString();
            if (it.key().startsWith(QStringLiteral("pre")) || it.key().startsWith(QStringLiteral("post"))
                || script.contains(QStringLiteral("--watch")) || it.key() == QStringLiteral("dev")) {
                continue;
            }
            result.append(command(QStringLiteral("npm:") + it.key(), {QStringLiteral("npm"), QStringLiteral("run"), it.key()}, kindOf(it.key()),
                                  QStringLiteral("package.json")));
        }
    }
    if (QFileInfo::exists(dir.filePath(QStringLiteral("CMakeLists.txt")))) {
        result.append(command(QStringLiteral("cmake:configure"), {QStringLiteral("cmake"), QStringLiteral("-S"), QStringLiteral("."), QStringLiteral("-B"), QStringLiteral("build")},
                              QStringLiteral("build"), QStringLiteral("CMakeLists.txt")));
        result.append(command(QStringLiteral("cmake:build"), {QStringLiteral("cmake"), QStringLiteral("--build"), QStringLiteral("build")}, QStringLiteral("build"),
                              QStringLiteral("CMakeLists.txt")));
        result.append(command(QStringLiteral("ctest"), {QStringLiteral("ctest"), QStringLiteral("--test-dir"), QStringLiteral("build"), QStringLiteral("--output-on-failure")},
                              QStringLiteral("test"), QStringLiteral("CMakeLists.txt")));
    }
    if (QFileInfo::exists(dir.filePath(QStringLiteral("Makefile")))) {
        result.append(command(QStringLiteral("make"), {QStringLiteral("make")}, QStringLiteral("build"), QStringLiteral("Makefile")));
        result.append(command(QStringLiteral("make:test"), {QStringLiteral("make"), QStringLiteral("test")}, QStringLiteral("test"), QStringLiteral("Makefile")));
    }
    if (QFileInfo::exists(dir.filePath(QStringLiteral("Cargo.toml")))) {
        result.append(command(QStringLiteral("cargo:build"), {QStringLiteral("cargo"), QStringLiteral("build")}, QStringLiteral("build"), QStringLiteral("Cargo.toml")));
        result.append(command(QStringLiteral("cargo:test"), {QStringLiteral("cargo"), QStringLiteral("test")}, QStringLiteral("test"), QStringLiteral("Cargo.toml")));
    }
    if (QFileInfo::exists(dir.filePath(QStringLiteral("go.mod")))) {
        result.append(command(QStringLiteral("go:build"), {QStringLiteral("go"), QStringLiteral("build"), QStringLiteral("./...")}, QStringLiteral("build"), QStringLiteral("go.mod")));
        result.append(command(QStringLiteral("go:test"), {QStringLiteral("go"), QStringLiteral("test"), QStringLiteral("./...")}, QStringLiteral("test"), QStringLiteral("go.mod")));
    }
    // The source names the file that was actually found.
    for (const QString &marker : {QStringLiteral("pytest.ini"), QStringLiteral("pyproject.toml"), QStringLiteral("setup.cfg")}) {
        if (QFileInfo::exists(dir.filePath(marker))) {
            result.append(command(QStringLiteral("pytest"), {QStringLiteral("python3"), QStringLiteral("-m"), QStringLiteral("pytest"), QStringLiteral("-q")},
                                  QStringLiteral("test"), marker));
            break;
        }
    }
    return result;
}
}
