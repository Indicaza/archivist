#pragma once

#include <QString>
#include <QStringList>

// What may become a memory, and what may leave the computer (MEMORY.md,
// "Admission"). Every path that stores memory text goes through
// Memory::remember or Memory::correct, and both call admit(); summaries are
// built from redacted() text. Deterministic and local: nothing is sent to a
// model to decide whether it is sensitive.
//
// What it can guarantee: text matching the credential rules below is never
// stored, embedded or sent for AI-assisted processing. What it cannot:
// recognise every secret (a password with no keyword and no secret-like
// shape, "the code is the dog's name"), or every private detail.
namespace Memory::Admission
{
// Who the text comes from.
enum class Purpose
{
    Automatic, // formed from a conversation by rules or a model
    Person,    // the person typed it as a memory (a correction, an edit)
};

enum class Verdict
{
    Admit,
    AdmitPersonal, // stored, marked personal: never sent to an external provider
    Refuse,
};

struct Result
{
    Verdict verdict = Verdict::Admit;
    QString reason; // why it was refused or marked, for diagnostics (never the text)
};

// A credential anywhere in the text, over any number of lines or quotes:
// a secret keyword followed by a value ("the wifi password is hunter2",
// "PIN: 4471", "API_KEY=..."), a known key shape (sk-, ghp_, github_pat_,
// xox?-, AKIA, AIza, JWTs, PEM private keys, user:pass@ URLs, Bearer
// tokens), a long mixed-case random token, a card number that passes the
// Luhn check, or a US social security number.
[[nodiscard]] bool containsCredential(const QString &text);

// Names a kind of secret at all ("the vault code", "my password"), with or
// without a value. Used on the parts of a message that holds a credential
// somewhere, so a value split from its keyword is not kept either.
[[nodiscard]] bool mentionsSecret(const QString &text);

// Health, religion, politics, sexuality, ethnicity, finances, criminal
// record (UserObservations::touchesSensitiveTraits).
[[nodiscard]] bool touchesPersonal(const QString &text);

// Credentials are always refused. Automatic: personal details are refused.
// Person: personal details are admitted and marked personal.
[[nodiscard]] Result admit(const QString &text, Purpose purpose);

// The text with every sentence or line that holds a credential or a
// personal detail removed (for summaries and titles). Empty when nothing
// safe is left.
[[nodiscard]] QString redacted(const QString &text);

// Whether a stored memory's text may be sent to an external provider
// (embeddings, AI-assisted processing): never when personal, and checked
// again here in case the rules grew since it was stored.
[[nodiscard]] bool mayLeaveDevice(const QString &text, const QString &sensitivity);
}
