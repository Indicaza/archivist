#pragma once

#include <QString>
#include <QVariantList>

// The commands a project declares, found from its own files so an agent
// doesn't have to guess how to build or test it: package.json scripts,
// CMake, Make, Cargo, Go and pytest. Read-only; nothing runs here.
namespace ProjectCommands
{
// [{id, argv, kind (build|test|lint|run), source}] for the folder `root`.
[[nodiscard]] QVariantList detect(const QString &root);
}
