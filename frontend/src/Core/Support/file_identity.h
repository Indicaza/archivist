#pragma once

#include <QString>

// Whether two names refer to the same file or directory, by its identity on
// disk (device and inode; volume and file index on Windows), without
// following a final link. Used to recognise a case-only rename on a
// case-insensitive volume (macOS, Windows), where "Notes.txt" already
// "exists" because it is "notes.txt".
namespace FileIdentity
{
[[nodiscard]] bool sameFile(const QString &first, const QString &second);
}
