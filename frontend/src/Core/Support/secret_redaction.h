#pragma once

#include <QString>
#include <QStringList>

// Provider replies sometimes quote the credential they were sent ("Incorrect
// API key provided: sk-…"). Every provider message passes through here
// before it is shown, logged or written to a cache, so a key never leaves
// memory by way of an error.
namespace SecretRedaction
{
// Replaces each of `secrets` (exact text) and anything shaped like an API
// key or bearer token with "[redacted]", and caps the result at `maxLength`
// characters.
[[nodiscard]] QString redact(const QString &text, const QStringList &secrets = {}, int maxLength = 400);
}
