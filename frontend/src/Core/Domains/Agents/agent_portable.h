#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantMap>

// Agent definitions that travel: export to a file, import on another
// machine, compare for versioning.
//
// A portable definition holds only the fields a person designs (name, role,
// personality {text, extensions}, instructions, generation, context,
// policy), format 2. Format 1 files (identity, profession, doctrine,
// outputContract, systemInstructions) still import, through AgentLegacy.
// Ids, timestamps,
// built-in and archive flags stay behind, and nothing else is copied, so a
// credential, a Chat or a private path can't ride along. Import goes through
// the same validation as creating an Agent by hand.
namespace AgentPortable
{
inline const QString format = QStringLiteral("archivist.agent");
inline constexpr int formatVersion = 2;

[[nodiscard]] QVariantMap definition(const QVariantMap &agent);
// A stored definition in format 2, whatever format it was recorded in: an
// old version's legacy fields are consolidated (AgentLegacy). Used to run,
// compare and restore versions recorded before format 2.
[[nodiscard]] QVariantMap canonical(const QVariantMap &stored, bool builtIn);
// SHA-256 of the definition's canonical JSON (keys sorted), hex.
[[nodiscard]] QString definitionHash(const QVariantMap &definition);

// {format, formatVersion, definition}
[[nodiscard]] QVariantMap exportAgent(CoreDatabase &database, const QString &agentId);
// Creates a new Agent from an exported document. Refuses another format or
// a newer formatVersion with a reason; never overwrites an existing Agent.
QVariantMap importAgent(CoreDatabase &database, const QVariantMap &document, const QString &modelCachePath = {});

// Files (.archivist-agent.json). writeFile replaces the file only once the
// whole document is written. readFile refuses a file over maximumFileBytes
// or one that isn't a JSON object, with a reason a person can act on.
inline constexpr qint64 maximumFileBytes = 1024 * 1024;
void writeFile(const QVariantMap &document, const QString &path);
[[nodiscard]] QVariantMap readFile(const QString &path);
}
