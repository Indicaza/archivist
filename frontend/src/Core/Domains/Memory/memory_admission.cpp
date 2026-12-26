#include "memory_admission.h"

#include "Core/Domains/UserIntelligence/user_observations.h"

#include <QRegularExpression>

namespace
{
using QRE = QRegularExpression;

// A secret keyword with a value after it on the same line. The value must
// not be an ordinary word ("the token is stored in the vault" is not a
// secret).
const QRE &keywordWithValue()
{
    static const QRE pattern(
        QStringLiteral(
            "\\b(?:passwords?|passwd|pwd|pass\\s*phrase|passphrase|pass\\s*code|passcode|pin(?:\\s*(?:code|number))?|"
            "api[\\s_-]?keys?|access[\\s_-]?keys?|secret(?:[\\s_-]?keys?)?|client[\\s_-]?secret|"
            "(?:auth|access|refresh|bearer|api|session)[\\s_-]?tokens?|tokens?|private[\\s_-]?keys?|ssh[\\s_-]?keys?|"
            "otp|2fa(?:\\s*code)?|one[\\s-]time\\s+(?:code|password)|recovery\\s+(?:codes?|phrase)|backup\\s+codes?|seed\\s+phrase|mnemonic|"
            "security\\s+code|cvv|cvc|(?:gate|door|alarm|garage|lock|locker)\\s+code|safe\\s+combination|combination|"
            "login|credentials?|username\\s+and\\s+password)\\b"
            "[^\\n]{0,24}?\\s*(?:\\bis\\b|\\bwas\\b|\\bare\\b|=|:|->|=>|\\bof\\b)\\s*[\"'“‘`(\\[]?\\s*"
            "(?!(?:in|on|at|the|a|an|my|our|your|stored|saved|kept|managed|rotated|required|needed|set|not|now|under|available|"
            "expired|valid|invalid|missing|empty|secret|private|safe|somewhere|there|here|changed|reset|elsewhere|written|shared|"
            "different|same|long|short|strong|weak|fine|ok|okay|wrong|correct|incorrect|old|new|used|unused|enabled|disabled)\\b)"
            "[^\\s\"'”’`)\\]]{3,}"
        ),
        QRE::CaseInsensitiveOption
    );
    return pattern;
}

const QList<QRE> &shapes()
{
    static const QList<QRE> list{
        QRE(QStringLiteral("\\bsk-(?:proj-|ant-|live-)?[A-Za-z0-9_\\-]{16,}")),
        QRE(QStringLiteral("\\b(?:sk|rk|pk)_(?:live|test)_[A-Za-z0-9]{16,}")),
        QRE(QStringLiteral("\\bgh[pousr]_[A-Za-z0-9]{30,}")),
        QRE(QStringLiteral("\\bgithub_pat_[A-Za-z0-9_]{40,}")),
        QRE(QStringLiteral("\\bglpat-[A-Za-z0-9_\\-]{20,}")),
        QRE(QStringLiteral("\\bxox[abprs]-[A-Za-z0-9-]{10,}")),
        QRE(QStringLiteral("\\b(?:AKIA|ASIA)[0-9A-Z]{16}\\b")),
        QRE(QStringLiteral("\\bAIza[0-9A-Za-z_\\-]{35}")),
        QRE(QStringLiteral("\\beyJ[A-Za-z0-9_-]{8,}\\.eyJ[A-Za-z0-9_-]{8,}\\.[A-Za-z0-9_-]{8,}")),
        QRE(QStringLiteral("-----BEGIN [A-Z ]*PRIVATE KEY-----")),
        QRE(QStringLiteral("\\b[a-z][a-z0-9+.\\-]*://[^\\s:/@]+:[^\\s@/]+@"), QRE::CaseInsensitiveOption),
        QRE(QStringLiteral("\\bBearer\\s+[A-Za-z0-9._~+/=\\-]{16,}")),
        QRE(QStringLiteral("^\\s*(?:export\\s+)?[A-Za-z0-9_]*(?:KEY|TOKEN|SECRET|PASSWORD|PASSWD|PASS|PWD)[A-Za-z0-9_]*\\s*[=:]\\s*\\S+"),
            QRE::MultilineOption | QRE::CaseInsensitiveOption),
        QRE(QStringLiteral("\\b\\d{3}-\\d{2}-\\d{4}\\b")),
    };
    return list;
}

// A random-looking token: long, and mixing upper case, lower case and
// digits. Pure hex (commit ids, hashes) and ordinary identifiers are not.
bool randomToken(const QString &text)
{
    static const QRE token(QStringLiteral("[A-Za-z0-9+/=_\\-]{24,}"));
    auto matches = token.globalMatch(text);
    while (matches.hasNext()) {
        const QString value = matches.next().captured(0);
        bool upper = false;
        bool lower = false;
        bool digit = false;
        int transitions = 0;
        QChar previous;
        for (const QChar c : value) {
            upper = upper || c.isUpper();
            lower = lower || c.isLower();
            digit = digit || c.isDigit();
            if (!previous.isNull() && (previous.isDigit() != c.isDigit() || previous.isUpper() != c.isUpper())) {
                ++transitions;
            }
            previous = c;
        }
        // CamelCaseIdentifiers have few transitions; keys have many.
        if (upper && lower && digit && transitions >= value.size() / 4) {
            return true;
        }
    }
    return false;
}

bool cardNumber(const QString &text)
{
    static const QRE candidate(QStringLiteral("\\b(?:\\d[ -]?){12,18}\\d\\b"));
    auto matches = candidate.globalMatch(text);
    while (matches.hasNext()) {
        QString digits = matches.next().captured(0);
        digits.remove(QLatin1Char(' ')).remove(QLatin1Char('-'));
        if (digits.size() < 13 || digits.size() > 19) {
            continue;
        }
        int sum = 0;
        bool alternate = false;
        for (qsizetype index = digits.size() - 1; index >= 0; --index) {
            int n = digits.at(index).digitValue();
            if (alternate) {
                n *= 2;
                if (n > 9) {
                    n -= 9;
                }
            }
            sum += n;
            alternate = !alternate;
        }
        if (sum % 10 == 0) {
            return true;
        }
    }
    return false;
}

QStringList parts(const QString &text)
{
    static const QRE boundary(QStringLiteral("(?<=[.!?])\\s+|\\n+"));
    QStringList result;
    for (const QString &part : text.split(boundary, Qt::SkipEmptyParts)) {
        if (!part.trimmed().isEmpty()) {
            result.append(part.trimmed());
        }
    }
    return result;
}
}

namespace Memory::Admission
{
bool containsCredential(const QString &text)
{
    if (text.isEmpty()) {
        return false;
    }
    if (keywordWithValue().match(text).hasMatch()) {
        return true;
    }
    for (const QRE &shape : shapes()) {
        if (shape.match(text).hasMatch()) {
            return true;
        }
    }
    return randomToken(text) || cardNumber(text);
}

bool mentionsSecret(const QString &text)
{
    static const QRE keyword(
        QStringLiteral("\\b(?:passwords?|passwd|pwd|passphrase|pass\\s*code|passcode|pin|api[\\s_-]?keys?|access[\\s_-]?keys?|secrets?|tokens?|"
                       "private[\\s_-]?keys?|ssh|otp|2fa|recovery|seed\\s+phrase|mnemonic|cvv|cvc|code|combination|login|credentials?|username)\\b"),
        QRE::CaseInsensitiveOption
    );
    return keyword.match(text).hasMatch();
}

bool touchesPersonal(const QString &text)
{
    return UserObservations::touchesSensitiveTraits(text);
}

Result admit(const QString &text, Purpose purpose)
{
    if (containsCredential(text)) {
        return {Verdict::Refuse, QStringLiteral("credential")};
    }
    if (touchesPersonal(text)) {
        if (purpose == Purpose::Person) {
            return {Verdict::AdmitPersonal, QStringLiteral("personal")};
        }
        return {Verdict::Refuse, QStringLiteral("personal")};
    }
    return {};
}

QString redacted(const QString &text)
{
    const QStringList all = parts(text);
    QStringList kept;
    for (const QString &part : all) {
        if (!containsCredential(part) && !touchesPersonal(part)) {
            kept.append(part);
        }
    }
    QString joined = kept.join(QLatin1Char(' ')).simplified();
    if (!containsCredential(joined)) {
        return joined;
    }
    // A secret split over parts ("password:" then the value on the next
    // line): drop every part that names a secret and the part after it.
    kept.clear();
    for (qsizetype index = 0; index < all.size(); ++index) {
        const QString &part = all.at(index);
        if (mentionsSecret(part)) {
            // Its value is elsewhere when the part itself holds none.
            if (!containsCredential(part)) {
                ++index;
            }
            continue;
        }
        if (!containsCredential(part) && !touchesPersonal(part)) {
            kept.append(part);
        }
    }
    joined = kept.join(QLatin1Char(' ')).simplified();
    return containsCredential(joined) ? QString() : joined;
}

bool mayLeaveDevice(const QString &text, const QString &sensitivity)
{
    return sensitivity != QStringLiteral("personal") && !containsCredential(text) && !touchesPersonal(text);
}
}
