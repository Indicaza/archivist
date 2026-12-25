#include "memory_identity.h"

#include <QCryptographicHash>
#include <QList>
#include <QPair>
#include <QRegularExpression>

namespace Memory::Identity
{
QString contentHash(const QString &content)
{
    // NFC so the same text typed on two systems is one memory; case and
    // runs of spaces folded; a final full stop dropped. Every other
    // character counts.
    QString text = content.normalized(QString::NormalizationForm_C).simplified().toLower();
    while (text.endsWith(QLatin1Char('.')) || text.endsWith(QLatin1Char('!'))) {
        text.chop(1);
    }
    return QString::fromLatin1(QCryptographicHash::hash(QStringLiteral("v2\n").toUtf8() + text.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString inferProperty(const QString &subject, const QString &content)
{
    using QRE = QRegularExpression;
    static const QList<QPair<QString, QRE>> properties{
        {QStringLiteral("name"),
         QRE(QStringLiteral("\\b(?:(?:is|are|was|were|be)\\s+(?:(?:now|also|first|originally|once|later|then|briefly|still|actually|really)\\s+)?(?:called|named|known\\s+as|nicknamed)|(?:got\\s+|been\\s+|was\\s+)?renamed(?:\\s+to)?|name\\s+(?:is|was|changed))\\b"),
             QRE::CaseInsensitiveOption)},
        {QStringLiteral("owner"),
         QRE(QStringLiteral("\\b(?:owned\\s+by|belongs?\\s+to|owner\\s+(?:is|was)|now\\s+owns|bought\\s+by|acquired\\s+by)\\b"), QRE::CaseInsensitiveOption)},
        {QStringLiteral("manager"), QRE(QStringLiteral("\\b(?:reports?\\s+to|answers?\\s+to|works\\s+(?:for|under))\\b"), QRE::CaseInsensitiveOption)},
        {QStringLiteral("lead"),
         QRE(QStringLiteral("\\b(?:led\\s+by|lead\\s+(?:is|was)|run\\s+by|managed\\s+by|in\\s+charge\\s+of|maintained\\s+by|maintainer\\s+(?:is|was)|captain\\s+(?:is|was)|leader\\s+(?:is|was))\\b"),
             QRE::CaseInsensitiveOption)},
        {QStringLiteral("price"),
         QRE(QStringLiteral("[$€£¥]\\s?\\d|\\b\\d+(?:[.,]\\d+)?\\s*(?:dollars|euros|pounds|usd|eur|gbp|bucks)\\b|\\b(?:costs?|price[sd]?|priced|fee|rate)\\b"),
             QRE::CaseInsensitiveOption)},
        {QStringLiteral("time"),
         QRE(QStringLiteral("\\b\\d{1,2}:\\d{2}\\s*(?:am|pm)?\\b|\\b\\d{1,2}\\s*(?:am|pm)\\b|\\b(?:leaves|departs|starts|begins|opens|closes|arrives|ends)\\s+at\\b|\\b(?:noon|midnight)\\b"),
             QRE::CaseInsensitiveOption)},
        {QStringLiteral("date"),
         QRE(QStringLiteral("\\b\\d{4}-\\d{2}-\\d{2}\\b|\\b(?:on|every|next|each)\\s+(?:monday|tuesday|wednesday|thursday|friday|saturday|sunday|weekday|weekend)s?\\b|"
                            "\\b(?:january|february|march|april|may|june|july|august|september|october|november|december)\\s+\\d{1,2}\\b|"
                            "\\b(?:due|deadline|ships?|launch(?:es)?|release[sd]?)\\s+(?:on|by|in)\\b"),
             QRE::CaseInsensitiveOption)},
        {QStringLiteral("version"), QRE(QStringLiteral("\\bversion\\b|\\bv\\d+(?:\\.\\d+)+\\b"), QRE::CaseInsensitiveOption)},
        {QStringLiteral("status"),
         QRE(QStringLiteral("\\b(?:shelved|paused|on\\s+hold|cancel+ed|deferred|postponed|abandoned|dropped|shipped|released|launched|finished|completed|"
                            "in\\s+progress|blocked|deprecated|archived|resumed|revived|back\\s+on|priority|prioriti[sz]ed)\\b"),
             QRE::CaseInsensitiveOption)},
        {QStringLiteral("technology"),
         QRE(QStringLiteral("\\b(?:uses|using|runs\\s+on|built\\s+(?:with|on)|written\\s+in|powered\\s+by|(?:switched|migrated|moved|ported)\\s+(?:to|from)\\s+[A-Z])"),
             QRE::CaseInsensitiveOption)},
        {QStringLiteral("location"),
         QRE(QStringLiteral("\\b(?:lives\\s+(?:in|at)|located\\s+(?:in|at)|based\\s+in|headquartered\\s+in|(?:moved|relocated)\\s+to|"
                            "(?:is|are|was)\\s+(?:now\\s+)?(?:in|at)\\s+(?:the\\s+)?[A-Z]|(?:recorded|held|hosted|filmed|kept|stored)\\s+(?:in|at)\\b)"),
             QRE::CaseInsensitiveOption)},
        {QStringLiteral("colour"),
         QRE(QStringLiteral("\\b(?:is|are|was|painted|now)\\s+(?:now\\s+)?(?:red|orange|yellow|green|blue|purple|violet|pink|black|white|grey|gray|brown|silver|gold|teal|crimson|navy)\\b"),
             QRE::CaseInsensitiveOption)},
        {QStringLiteral("contact"),
         QRE(QStringLiteral("[\\w.+-]+@[\\w-]+\\.[\\w.]+|\\+?\\d[\\d ()-]{7,}\\d|\\b(?:email|phone|number|address)\\s+(?:is|was)\\b"), QRE::CaseInsensitiveOption)},
    };
    if (subject.isEmpty()) {
        return {};
    }
    // Look at what is said about the subject, not at the subject itself
    // ("The price list is in the wiki" sets a location, not a price).
    QString predicate = content;
    const qsizetype at = content.toLower().indexOf(subject.section(QLatin1Char(' '), -1));
    if (at >= 0) {
        predicate = content.mid(at + subject.section(QLatin1Char(' '), -1).size());
    }
    for (const auto &[name, pattern] : properties) {
        if (pattern.match(predicate).hasMatch()) {
            return name;
        }
    }
    // "The event store is Postgres", "the API stays REST": what the thing
    // is, by name. A lower-case value ("is fast", "is red") says something
    // else about it, and complementary facts never replace each other.
    static const QRE identity(QStringLiteral("^\\s*(?:is|are|stays|remains)\\s+(?:now\\s+|still\\s+|again\\s+)?(?:the\\s+|an?\\s+)?\\p{Lu}"),
                              QRE::UseUnicodePropertiesOption);
    if (identity.match(predicate).hasMatch()) {
        return QStringLiteral("identity");
    }
    // "The countertop will be quartz": what it is going to be.
    static const QRE planned(QStringLiteral("^\\s*will\\s+(?:now\\s+)?be\\s+"), QRE::CaseInsensitiveOption);
    if (planned.match(predicate).hasMatch()) {
        return QStringLiteral("plan");
    }
    // A stated change ("is now", "again") replaces what the slot held.
    static const QRE change(QStringLiteral("\\b(?:is|are)\\s+now\\b|\\b(?:changed|switched)\\s+to\\b|\\bno\\s+longer\\b|\\bagain\\b"), QRE::CaseInsensitiveOption);
    return change.match(predicate).hasMatch() ? QStringLiteral("state") : QString();
}
}
