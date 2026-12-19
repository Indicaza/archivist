#include "secret_redaction.h"

#include <QRegularExpression>

namespace SecretRedaction
{
QString redact(const QString &text, const QStringList &secrets, int maxLength)
{
    static const QString marker = QStringLiteral("[redacted]");
    QString result = text;

    for (const QString &secret : secrets) {
        const QString trimmed = secret.trimmed();

        // Very short values would erase ordinary words; keys are long.
        if (trimmed.size() >= 8) {
            result.replace(trimmed, marker);
        }
    }

    // "Bearer <token>" and "api_key=…" style fragments.
    static const QRegularExpression bearer(QStringLiteral(R"((Bearer|Basic)\s+[^\s"',;]+)"), QRegularExpression::CaseInsensitiveOption);
    result.replace(bearer, QStringLiteral("\\1 ") + marker);
    static const QRegularExpression assignment(
        QStringLiteral(R"(\b(api[_-]?key|access[_-]?token|secret|password|authorization)(["']?\s*[:=]\s*["']?)[^\s"',;&]{6,})"),
        QRegularExpression::CaseInsensitiveOption
    );
    result.replace(assignment, QStringLiteral("\\1\\2") + marker);
    // OpenAI-style keys (sk-…, sk-proj-…, rk-…), masked or not.
    static const QRegularExpression keyShape(QStringLiteral(R"(\b(sk|rk|pk)-[A-Za-z0-9_\-\*\.]{6,})"));
    result.replace(keyShape, marker);
    // Any other long opaque token with digits in it.
    static const QRegularExpression opaque(QStringLiteral(R"(\b(?=[A-Za-z_\-]*\d)[A-Za-z0-9_\-]{40,}\b)"));
    result.replace(opaque, marker);

    if (maxLength > 0 && result.size() > maxLength) {
        result = result.left(maxLength - 1).trimmed() + QChar(0x2026);
    }

    return result;
}
}
