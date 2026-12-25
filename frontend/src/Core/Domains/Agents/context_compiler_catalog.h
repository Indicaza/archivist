#pragma once

#include <QString>
#include <QVariantList>
#include <QVariantMap>

// Config validation for the Context Compilers registered in
// backend/src/core/cognition/conscious/context/ContextCompilerRegistry.ts.
// Only the config schemas are ported here; compiling context still runs in
// the AI runtime.
namespace ContextCompilerCatalog
{
[[nodiscard]] bool has(const QString &id, int version);
// The newest registered version of a compiler, or 0 when it is unknown.
[[nodiscard]] int latestVersion(const QString &id);

// Throws CoreError with the same message the Node registry produced when the
// compiler is unknown or the config does not match its schema.
void validateConfig(const QString &id, int version, const QVariantMap &config);

// Every registered compiler and its config fields, for tools that let a
// person or a program choose settings (the Intelligence Lab's dimensions):
// [{id, version, fields: [{key, type: "integer"|"enum"|"text", minimum, maximum,
// options[], maximumLength, optional}]}]. The same schema validateConfig enforces.
[[nodiscard]] QVariantList describe();
}
