#pragma once

#include <QString>
#include <QStringList>
#include <optional>

// Where harness experiments may run. A harness run writes Agents, tasks and
// usage into a profile's database, so it must never land in a person's real
// profile by accident.
//
// A profile is disposable when Archivist made it for experiments: it holds
// the marker file below. prepare() accepts a folder that is missing or
// empty (and marks it), or one already marked; it refuses anything else,
// above all a folder with an archivist.db and no marker, which is what a
// real profile looks like. With no folder named, tools use a temporary one.
namespace HarnessProfile
{
inline const QString markerFile = QStringLiteral(".archivist-harness-profile");

// The absolute folder to use, marked, or nullopt with the reason.
[[nodiscard]] std::optional<QString> prepare(const QString &requested, QString *error = nullptr);
[[nodiscard]] bool isDisposable(const QString &directory);
// Provider credentials an experiment must not inherit from the shell
// (OPENAI_API_KEY, OPENAI_BASE_URL). Removed from this process's
// environment; returns which were set.
QStringList scrubAmbientCredentials();
}
