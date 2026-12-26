#pragma once

#include <QString>

// What makes two memories the same, and when two memories conflict
// (MEMORY.md, "Identity and time").
//
//   exact identity   contentHash: the text with case and spacing folded and
//                    nothing else ("1.25" ≠ "125", "C" ≠ "C++", "v2.10" ≠
//                    "v2.1"). Equal hashes in one place are one memory.
//   search text      the FTS index (stemmed terms) and the embedding index
//                    (meaning). Never used to merge.
//   slot             subject + property ("ship" + "name"). Only memories
//                    in the same slot replace each other over time; "the
//                    ship is red" and "the ship is fast" are complementary.
//   validity         valid_from / valid_until intervals per slot.
namespace Memory::Identity
{
// Exact identity of a memory's text, version 2.
[[nodiscard]] QString contentHash(const QString &content);

// The property a statement sets about its subject, from its wording: name,
// owner, location, time, date, price, version, lead, status, colour,
// count, contact, or empty when it can't be told (then it replaces
// nothing). `content` is the whole statement, `subject` its normalized
// subject.
[[nodiscard]] QString inferProperty(const QString &subject, const QString &content);
}
