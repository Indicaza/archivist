#include "memory_formation.h"

#include "memory_admission.h"
#include "memory_retrieval.h"

#include "Core/Domains/UserIntelligence/user_observations.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace
{
QString nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QStringList sentences(const QString &text)
{
    // Sentence ends: ". " "! " "? " or a line break. File names and
    // versions ("v2.3", "main.cpp") survive because a space must follow.
    static const QRegularExpression boundary(QStringLiteral("(?<=[.!?])\\s+|\\n+"));
    QStringList result;
    for (const QString &part : text.split(boundary, Qt::SkipEmptyParts)) {
        const QString sentence = part.trimmed();
        if (!sentence.isEmpty()) {
            result.append(sentence);
        }
    }
    return result;
}

QString capitalized(QString text)
{
    text = text.trimmed();
    if (!text.isEmpty()) {
        text[0] = text.at(0).toUpper();
    }
    if (!text.isEmpty() && !QStringLiteral(".!?").contains(text.back())) {
        text += QLatin1Char('.');
    }
    return text;
}

bool hedged(const QString &sentence)
{
    static const QRegularExpression hedge(
        QStringLiteral("\\b(?:maybe|perhaps|i\\s+think|i\\s+guess|probably|might|not\\s+sure|i\\s+wonder|possibly|could\\s+be|what\\s+if|hypothetically|imagine)\\b"),
        QRegularExpression::CaseInsensitiveOption
    );
    return hedge.match(sentence).hasMatch();
}

bool isQuestion(const QString &sentence)
{
    static const QRegularExpression interrogative(
        QStringLiteral("^(?:who|what|when|where|why|how|which|is|are|was|were|do|does|did|can|could|would|should|will|shall|may)\\b"),
        QRegularExpression::CaseInsensitiveOption
    );
    return sentence.endsWith(QLatin1Char('?')) || interrogative.match(sentence).hasMatch();
}

// The subject of "<subject> is/are/was/... <value>", or empty.
QString subjectOf(const QString &statement)
{
    static const QRegularExpression copula(
        QStringLiteral("^(.{3,80}?)\\s+(?:is\\s+now|are\\s+now|has\\s+been\\s+(?:renamed|moved|changed)\\s+to|was\\s+(?:renamed|moved|changed)\\s+to|"
                       "(?:got\\s+)?(?:renamed|moved|changed|switched)\\s+to|is\\s+called|are\\s+called|is\\s+named|is|are|lives\\s+in|lives\\s+at|"
                       "will\\s+be|belongs\\s+to|owns|uses|depends\\s+on|relies\\s+on|runs\\s+on|meets\\s+(?:on|at|in)|happens\\s+(?:on|in|at)|"
                       "(?:now\\s+)?(?:leaves|departs|arrives|opens|closes|starts|begins|ends)\\s+(?:at|on))\\s+(.+)$"),
        QRegularExpression::CaseInsensitiveOption
    );
    const auto match = copula.match(statement.trimmed());
    if (!match.hasMatch()) {
        return {};
    }
    QString subject = match.captured(1);
    // "Big news: after the refit, the ship is now ...": the subject is the
    // phrase after the last clause break.
    const qsizetype lastBreak = std::max({subject.lastIndexOf(QLatin1Char(':')), subject.lastIndexOf(QLatin1Char(',')), subject.lastIndexOf(QLatin1Char(';')),
                                          subject.lastIndexOf(QStringLiteral(" - ")), subject.lastIndexOf(QStringLiteral("—"))});
    if (lastBreak >= 0) {
        subject = subject.mid(lastBreak + 1);
    }
    // "We think the X" / "So the X": drop leading filler.
    static const QRegularExpression filler(QStringLiteral("^(?:so|and|but|also|ok(?:ay)?|well|now|today|currently|btw|by\\s+the\\s+way)[,\\s]+"),
                                           QRegularExpression::CaseInsensitiveOption);
    subject.remove(filler);
    // A pronoun or a clause is not a subject.
    static const QRegularExpression pronoun(QStringLiteral("^(?:it|this|that|there|here|he|she|they|we|i|you|which|what|who)$"),
                                            QRegularExpression::CaseInsensitiveOption);
    if (pronoun.match(subject.trimmed()).hasMatch() || subject.split(QLatin1Char(' '), Qt::SkipEmptyParts).size() > 8) {
        return {};
    }
    return Memory::normalizeSubject(subject);
}

// The slot a decision fills: "we decided to move the event store from
// Postgres to SQLite" is about the event store's value, as "the event store
// is SQLite" would be; "we decided to buy the second oven from Rofco" is
// about who supplies the second oven. {subject, property}; empty when the
// decision's frame isn't recognized (it then replaces nothing).
QPair<QString, QString> decisionSlot(const QString &statement)
{
    using QRE = QRegularExpression;
    static const QRE prefix(QStringLiteral("^(?:(?:we|i)\\s+(?:have\\s+)?(?:decided|agreed|chose|settled\\s+on|are\\s+going\\s+with|went\\s+with|picked)|decision\\s*:)"
                                           "\\s*(?:(?:on|that|to)\\s+)?"),
                            QRE::CaseInsensitiveOption);
    QString body = statement.trimmed();
    body.remove(prefix);
    while (!body.isEmpty() && QStringLiteral(".!").contains(body.back())) {
        body.chop(1);
    }
    // move / switch / migrate / change / port <thing> [from A] [back] to B
    static const QRE change(QStringLiteral("^(?:move|switch|migrate|change|port|go\\s+back\\s+with|return)\\s+(.{2,60}?)\\s+(?:from\\s+.{1,60}?\\s+)?(?:back\\s+)?(?:to|onto)\\s+\\S.*$"),
                            QRE::CaseInsensitiveOption);
    // buy / order / get / source <thing> from <supplier>
    static const QRE supply(QStringLiteral("^(?:buy|order|get|source|purchase|rent|lease|hire)\\s+(.{2,60}?)\\s+from\\s+\\S.*$"), QRE::CaseInsensitiveOption);
    // drop / shelve / cancel / postpone <thing>
    static const QRE status(QStringLiteral("^(?:drop|shelve|cancel|abandon|pause|postpone|defer|stop|kill|resume|revive|restart)\\s+(.{2,60}?)(?:\\s+(?:until|for|till)\\b.*)?$"),
                            QRE::CaseInsensitiveOption);
    if (const auto match = change.match(body); match.hasMatch()) {
        return {Memory::normalizeSubject(match.captured(1)), QStringLiteral("identity")};
    }
    if (const auto match = supply.match(body); match.hasMatch()) {
        return {Memory::normalizeSubject(match.captured(1)), QStringLiteral("supplier")};
    }
    if (const auto match = status.match(body); match.hasMatch()) {
        return {Memory::normalizeSubject(match.captured(1)), QStringLiteral("status")};
    }
    // "we decided the main villain is the Drowned King": a statement.
    return {subjectOf(body), QString()};
}

// "The Lantern Guild controls Port Ilse": Port Ilse's controller.
// "The party has 340 gold": the party's gold.
QPair<QString, QString> relationSlot(const QString &statement)
{
    static const QRegularExpression pattern(QStringLiteral("^.{2,60}?\\s+(?:controls|rules|governs|runs|leads|owns|holds)\\s+(.+?)(?:\\s+(?:now|again|today))?[.!]*$"),
                                            QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(statement);
    return match.hasMatch() ? QPair<QString, QString>{Memory::normalizeSubject(match.captured(1)), QStringLiteral("controller")} : QPair<QString, QString>{};
}

QPair<QString, QString> countSlot(const QString &statement)
{
    static const QRegularExpression pattern(
        QStringLiteral("^(.{2,60}?)\\s+(?:has|have|holds|owns)\\s+(?:about\\s+|roughly\\s+|exactly\\s+)?(?:[$€£]?\\d[\\d,.]*|one|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve|fifteen|twenty|thirty|forty|fifty|a\\s+dozen|a\\s+hundred)\\s*([\\w-]+)"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(statement);
    if (!match.hasMatch()) {
        return {};
    }
    return {Memory::normalizeSubject(match.captured(1) + QLatin1Char(' ') + match.captured(2)), QStringLiteral("amount")};
}

// "Worldbuilding: the Lantern Guild ...", "After the heist the party ...":
// a short lead-in before the sentence's own subject. Empty when there is
// none.
QString withoutLeadIn(const QString &sentence)
{
    static const QRegularExpression labelled(QStringLiteral("^([^:]{1,40}):\\s+(?=\\S)"));
    static const QRegularExpression framed(
        QStringLiteral("^(?:after|before|during|since|following|last|this|at|in|on)\\s+(?:\\S+\\s+){1,3}(?=(?:the|our|my|their)\\s)"),
        QRegularExpression::CaseInsensitiveOption);
    if (const auto match = labelled.match(sentence); match.hasMatch() && match.captured(1).split(QLatin1Char(' '), Qt::SkipEmptyParts).size() <= 5) {
        return sentence.mid(match.capturedLength());
    }
    if (const auto match = framed.match(sentence); match.hasMatch()) {
        return sentence.mid(match.capturedLength());
    }
    // "Actually, the default theme is dark again."
    static const QRegularExpression spoken(QStringLiteral("^(?:actually|honestly|correction|update|ok(?:ay)?\\s+so|so)[,:]?\\s+(?=(?:the|our|my|their)\\s)"),
                                           QRegularExpression::CaseInsensitiveOption);
    if (const auto match = spoken.match(sentence); match.hasMatch()) {
        return sentence.mid(match.capturedLength());
    }
    return {};
}

// "Sam got a full-time job, so Lena Park is our editor from now on": the
// fact is the clause after the reason. Empty when there is none.
QString consequence(const QString &sentence)
{
    static const QRegularExpression marker(QStringLiteral(",\\s*so\\s+|;\\s+"), QRegularExpression::CaseInsensitiveOption);
    qsizetype last = -1;
    qsizetype length = 0;
    auto matches = marker.globalMatch(sentence);
    while (matches.hasNext()) {
        const auto match = matches.next();
        last = match.capturedStart();
        length = match.capturedLength();
    }
    if (last < 0) {
        return {};
    }
    const QString rest = sentence.mid(last + length).trimmed();
    return rest.split(QLatin1Char(' '), Qt::SkipEmptyParts).size() >= 3 ? rest : QString();
}

// "Lena Park is our editor from now on": a named person or thing filling a
// role. The role is the subject, so it replaces "our editor is Sam Ortiz".
QPair<QString, QString> roleSlot(const QString &statement)
{
    static const QRegularExpression pattern(QStringLiteral("^\\p{Lu}[\\w'’.-]*(?:\\s+\\p{Lu}[\\w'’.-]*){0,3}\\s+(?:is|are)\\s+(?:now\\s+)?(?:the|our|my|their)\\s+(.{2,40}?)"
                                                           "(?:\\s+(?:now|from\\s+now\\s+on|instead|again|these\\s+days))?[.!]*$"),
                                            QRegularExpression::UseUnicodePropertiesOption);
    const auto match = pattern.match(statement);
    return match.hasMatch() ? QPair<QString, QString>{Memory::normalizeSubject(match.captured(1)), QStringLiteral("identity")} : QPair<QString, QString>{};
}

// "The team grew to eight engineers", "The marketing budget was cut to
// 25,000 euros": the same slot as "The team has six engineers" (the team's
// engineers, an amount) or "The marketing budget is 40,000 euros" (the
// budget). Empty when the frame isn't recognized.
QPair<QString, QString> quantitySlot(const QString &statement)
{
    static const QRegularExpression pattern(
        QStringLiteral("^(.{2,60}?)\\s+(?:grew|rose|fell|dropped|shrank|increased|decreased|went\\s+(?:up|down)|"
                       "(?:was|were|got|has\\s+been|have\\s+been)\\s+(?:cut|raised|increased|reduced|lowered|bumped|doubled|halved))\\s+to\\s+"
                       "(?:about\\s+|roughly\\s+)?(?:[$€£]?\\d[\\d,.]*|one|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve|fifteen|twenty|"
                       "thirty|forty|fifty|a\\s+dozen|a\\s+hundred)\\s*([\\w-]+)?"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(statement);
    if (!match.hasMatch()) {
        return {};
    }
    static const QRegularExpression unit(QStringLiteral("^(?:euros?|dollars?|pounds?|usd|eur|gbp|bucks|percent|k|m|thousand|million|per\\s*cent)$"),
                                         QRegularExpression::CaseInsensitiveOption);
    const QString noun = match.captured(2);
    if (noun.isEmpty() || unit.match(noun).hasMatch()) {
        return {Memory::normalizeSubject(match.captured(1)), QString()}; // property inferred from the value
    }
    return {Memory::normalizeSubject(match.captured(1) + QLatin1Char(' ') + noun), QStringLiteral("amount")};
}

// "We moved the servers to Dublin": where the servers are.
QPair<QString, QString> movedSlot(const QString &statement)
{
    static const QRegularExpression pattern(QStringLiteral("^(?:we|i)\\s+(?:have\\s+)?(moved|relocated|switched|migrated)\\s+(.{2,60}?)\\s+to\\s+\\S"),
                                            QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(statement);
    if (!match.hasMatch()) {
        return {};
    }
    const bool place = match.captured(1).compare(QStringLiteral("moved"), Qt::CaseInsensitive) == 0
        || match.captured(1).compare(QStringLiteral("relocated"), Qt::CaseInsensitive) == 0;
    return {Memory::normalizeSubject(match.captured(2)), place ? QStringLiteral("location") : QStringLiteral("technology")};
}

// "Standup is at 9:30", "Standup moves to 10:15 from Monday": its time.
QPair<QString, QString> scheduleSlot(const QString &statement)
{
    static const QRegularExpression pattern(QStringLiteral("^(.{2,40}?)\\s+(?:is\\s+(?:now\\s+)?at|(?:now\\s+)?moves\\s+to|moved\\s+to|is\\s+moving\\s+to)\\s+\\d"),
                                            QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(statement);
    return match.hasMatch() ? QPair<QString, QString>{Memory::normalizeSubject(match.captured(1)), QStringLiteral("time")} : QPair<QString, QString>{};
}

// "Juno Hale reports to Pell Orrin": Juno Hale's manager.
QPair<QString, QString> managerSlot(const QString &statement)
{
    static const QRegularExpression pattern(QStringLiteral("^(.{2,40}?)\\s+(?:now\\s+)?(?:reports|answers)\\s+to\\s+\\S"), QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(statement);
    return match.hasMatch() ? QPair<QString, QString>{Memory::normalizeSubject(match.captured(1)), QStringLiteral("manager")} : QPair<QString, QString>{};
}

struct Rule
{
    QString name;
    QRegularExpression pattern;
    QString kind;
    double importance;
};

const QList<Rule> &rules()
{
    using QRE = QRegularExpression;
    static const QList<Rule> list{
        // Explicitly asked to remember: the strongest signal.
        {QStringLiteral("explicit"),
         // "Correction for the record: ..." and "Update: remember that ..."
         // say it just as plainly.
         QRE(QStringLiteral("^(?:(?:correction|update|actually)\\s*[:,\\-]?\\s*)?(?:please\\s+)?(?:remember|note|keep\\s+in\\s+mind|don'?t\\s+forget|for\\s+the\\s+record|fyi|for\\s+future\\s+reference|important)"
                            "(?:\\s+that)?\\s*[:,\\-]?\\s+(.{6,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.8},
        // Rules for how to work from now on.
        {QStringLiteral("procedure"),
         QRE(QStringLiteral("^((?:from\\s+now\\s+on|going\\s+forward|in\\s+the\\s+future|whenever|every\\s+time|always|never)\\b.{6,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::procedural,
         0.75},
        // How the person wants to be addressed or worked with, said at the
        // end ("Please call me Captain from now on."): the rule above only
        // caught a sentence that starts with "from now on".
        {QStringLiteral("procedure"),
         QRE(QStringLiteral("^((?:please\\s+)?(?:call\\s+me|address\\s+me\\s+as|refer\\s+to\\s+me\\s+as)\\s+\\S.{0,60}"
                            "|(?:please\\s+)?(?!(?:it|this|that|there|he|she|they|which|what|who)\\b).{6,120}?\\s+(?:from\\s+now\\s+on|going\\s+forward)[.!]*)$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::procedural,
         0.75},
        {QStringLiteral("procedure-steps"),
         QRE(QStringLiteral("^((?:the\\s+(?:way|steps?|process|procedure|workflow)\\s+(?:to|for)|to\\s+(?:deploy|release|build|ship|publish|run|test|restore|onboard)\\b).{10,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::procedural,
         0.7},
        // Decisions.
        {QStringLiteral("decision"),
         QRE(QStringLiteral("^((?:we|i)\\s+(?:have\\s+)?(?:decided|agreed|chose|settled\\s+on|are\\s+going\\s+with|went\\s+with|picked)\\b.{4,}|decision\\s*:\\s*.{4,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.75},
        // Changes: a newer fact replaces an older one.
        {QStringLiteral("change"),
         QRE(QStringLiteral("^(.{3,80}?\\s+(?:is\\s+now|are\\s+now|(?:has\\s+been|was|got)\\s+(?:renamed|moved|changed|switched)\\s+to|(?:renamed|moved|changed|switched)\\s+to)\\s+.{2,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.7},
        // Plans for this conversation's task.
        {QStringLiteral("plan"),
         QRE(QStringLiteral("^((?:the\\s+plan\\s+is|next\\s+(?:step|steps)\\s+(?:is|are)|our\\s+goal\\s+is|the\\s+goal\\s+is|todo\\s*:|to-do\\s*:)\\b.{4,})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::working,
         0.6},
        // A name in a role: "Hollow Oak Carpentry is the general contractor now."
        {QStringLiteral("role"),
         QRE(QStringLiteral("^(?!(?:It|This|That|There|Here|He|She|They|We|I|You|Which|What|Who)\\b)(\\p{Lu}[\\w'’.-]*(?:\\s+\\p{Lu}[\\w'’.-]*){0,3}\\s+(?:is|are)\\s+(?:now\\s+)?(?:the|our|my|their)\\s+.{2,40}?"
                            "(?:\\s+(?:now|from\\s+now\\s+on|instead|again|these\\s+days))?[.!]*)$"),
             QRE::UseUnicodePropertiesOption),
         Memory::Kind::semantic,
         0.5},
        // Who controls something: "The Lantern Guild controls Port Ilse." is
        // about Port Ilse, so "the Black Tide controls Port Ilse" replaces it.
        {QStringLiteral("relation"),
         QRE(QStringLiteral("^((?:the|our|my|their)\\s+.{2,60}?\\s+(?:controls|rules|governs|runs|leads|owns|holds)\\s+\\S.{1,80})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.5},
        // A count: "The party has 340 gold."
        {QStringLiteral("count"),
         QRE(QStringLiteral("^((?:the|our|my|their)\\s+.{2,60}?\\s+(?:has|have|holds|owns)\\s+(?:about\\s+|roughly\\s+|exactly\\s+)?(?:[$€£]?\\d[\\d,.]*|one|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve|fifteen|twenty|thirty|forty|fifty|a\\s+dozen|a\\s+hundred)\\s*\\w.{0,60})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.5},
        // A quantity changing: "The team grew to eight engineers."
        {QStringLiteral("quantity"),
         QRE(QStringLiteral("^((?:the|our|my|their)\\s+.{2,60}?\\s+(?:grew|rose|fell|dropped|shrank|increased|decreased|went\\s+(?:up|down)|"
                            "(?:was|were|got|has\\s+been|have\\s+been)\\s+(?:cut|raised|increased|reduced|lowered|bumped|doubled|halved))\\s+to\\s+.{1,60})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.5},
        // Something moved: "We moved the servers to Dublin."
        {QStringLiteral("moved"),
         QRE(QStringLiteral("^((?:we|i)\\s+(?:have\\s+)?(?:moved|relocated|switched|migrated)\\s+(?:the|our|my)\\s+.{2,60}?\\s+to\\s+\\S.{1,60})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.55},
        // A time: "Standup is at 9:30.", "Standup moves to 10:15 from Monday."
        {QStringLiteral("schedule"),
         QRE(QStringLiteral("^((?!(?:it|this|that|there|here|he|she|they|we|i|you)\\b)[\\w-]+(?:\\s+[\\w-]+){0,2}\\s+(?:is\\s+(?:now\\s+)?at|(?:now\\s+)?moves\\s+to|moved\\s+to|is\\s+moving\\s+to)\\s+"
                            "\\d{1,2}(?::\\d{2})?\\s*(?:am|pm)?\\b.{0,40})$"),
             QRE::CaseInsensitiveOption),
         Memory::Kind::semantic,
         0.5},
        // Who reports to whom: "Juno Hale reports to Pell Orrin."
        {QStringLiteral("manager"),
         QRE(QStringLiteral("^((?!(?:It|This|That|There|Here|He|She|They|We|I|You)\\b)\\p{Lu}[\\w'’.-]*(?:\\s+\\p{Lu}[\\w'’.-]*){0,2}\\s+(?:now\\s+)?(?:reports|answers)\\s+to\\s+\\p{Lu}.{1,60})$"),
             QRE::UseUnicodePropertiesOption),
         Memory::Kind::semantic,
         0.5},
        // A plain short statement of fact: "The staging bridge number is 4471.",
        // "Mira Vale's brother is named Tobin."
        {QStringLiteral("statement"),
         QRE(QStringLiteral("^((?:(?:the|our|my|their|his|her)\\s+|\\p{Lu}[\\w-]*(?:\\s+\\p{Lu}[\\w-]*){0,2}['’]s\\s+).{2,70}?\\s+"
                            "(?:is|are|will\\s+be|is\\s+called|are\\s+called|is\\s+named|lives\\s+in|belongs\\s+to|depends\\s+on|relies\\s+on|uses|runs\\s+on|meets\\s+(?:on|at|in)|"
                            "(?:now\\s+)?(?:leaves|departs|arrives|opens|closes|starts|begins|ends)\\s+(?:at|on))\\s+.{2,120})$"),
             QRE::CaseInsensitiveOption | QRE::UseUnicodePropertiesOption),
         Memory::Kind::semantic,
         0.45},
    };
    return list;
}

QVariantMap settings(CoreDatabase &database)
{
    const auto row = database.prepare(QStringLiteral("SELECT settings_json FROM user_profile WHERE id = 1")).one();
    if (!row) {
        return {};
    }
    return QJsonDocument::fromJson(row->value(QStringLiteral("settings_json")).toString().toUtf8()).object().toVariantMap();
}

// "On 2026-12-20, in “Atlas deploy”, the person started with: “…”.
// Outcome: …". Built only from admitted text: the title and the opening
// message are redacted (memory_admission.h) like any memory.
QString episode(const QString &date, const QString &title, const QString &firstAsk, const QStringList &outcomes)
{
    const QString ask = Memory::Admission::redacted(firstAsk).left(160);
    if (ask.isEmpty()) {
        return {};
    }
    const QString safeTitle = Memory::Admission::redacted(title).left(80);
    QString text = safeTitle.isEmpty() ? QStringLiteral("On %1, the person started a conversation with: “%2”").arg(date, ask)
                                       : QStringLiteral("On %1, in “%2”, the person started with: “%3”").arg(date, safeTitle, ask);
    if (!outcomes.isEmpty()) {
        text += QStringLiteral(" Outcome: ") + outcomes.join(QLatin1Char(' '));
    }
    return text.left(Memory::contentLimit);
}

QString statementTypeFor(const QString &rule, bool uncertain)
{
    if (uncertain) {
        return Memory::StatementType::assumption;
    }
    if (rule == QStringLiteral("decision")) {
        return Memory::StatementType::decision;
    }
    if (rule == QStringLiteral("procedure")) {
        return Memory::StatementType::preference;
    }
    if (rule == QStringLiteral("plan")) {
        return Memory::StatementType::plan;
    }
    return Memory::StatementType::fact;
}
}

namespace Memory
{
bool looksLikeCredential(const QString &text)
{
    return Admission::containsCredential(text);
}

QList<Candidate> extract(const Conversation &conversation)
{
    QList<Candidate> result;
    QSet<QString> seen;
    for (const Message &message : conversation.messages) {
        // Only what the person wrote. An assistant's earlier assertion is
        // never remembered as fact.
        if (message.role != QStringLiteral("user")) {
            continue;
        }
        // A credential somewhere in the message: no part of it that talks
        // about secrets is kept, even when the value sits on another line.
        const bool holdsSecret = Admission::containsCredential(message.content);
        for (const QString &raw : sentences(message.content)) {
            if (raw.size() < 8 || raw.size() > 400 || (holdsSecret && Admission::mentionsSecret(raw))
                || Admission::admit(raw, Admission::Purpose::Automatic).verdict == Admission::Verdict::Refuse) {
                continue;
            }
            // The sentence as written, else without its lead-in; what is
            // stored is still what the person wrote.
            const Rule *matched = nullptr;
            QString core;
            bool afterLeadIn = false;
            for (const QString &text : {raw, withoutLeadIn(raw), consequence(raw)}) {
                if (text.isEmpty()) {
                    continue;
                }
                for (const Rule &rule : rules()) {
                    if (const auto match = rule.pattern.match(text); match.hasMatch()) {
                        matched = &rule;
                        core = match.captured(1).trimmed();
                        break;
                    }
                }
                if (matched) {
                    break;
                }
                afterLeadIn = true;
            }
            if (!matched) {
                continue;
            }
            {
                const Rule &rule = *matched;
                QString statement = afterLeadIn ? raw.trimmed() : core;
                // "Remember: which room?" is still a question.
                if (isQuestion(statement) || isQuestion(raw)) {
                    continue;
                }
                const bool uncertain = hedged(statement);
                if (uncertain && rule.name != QStringLiteral("explicit")) {
                    continue;
                }
                statement = capitalized(statement);
                if (statement.size() > contentLimit || seen.contains(statement.toLower())) {
                    continue;
                }
                seen.insert(statement.toLower());
                Candidate candidate;
                candidate.rule = rule.name;
                NewMemory &memory = candidate.memory;
                memory.kind = rule.kind;
                memory.scope = Scope::agent;
                memory.agentId = conversation.agentId;
                memory.hatId = conversation.hatId;
                memory.libraryId = conversation.libraryId;
                memory.chatId = rule.kind == Kind::working ? conversation.chatId : QString();
                if (rule.kind == Kind::procedural) {
                    memory.subject.clear();
                } else if (rule.name == QStringLiteral("decision")) {
                    const auto [subject, property] = decisionSlot(core);
                    memory.subject = subject;
                    memory.property = property;
                } else if (rule.name == QStringLiteral("role")) {
                    const auto [subject, property] = roleSlot(core);
                    memory.subject = subject;
                    memory.property = property;
                } else if (rule.name == QStringLiteral("relation")) {
                    const auto [subject, property] = relationSlot(core);
                    memory.subject = subject;
                    memory.property = property;
                } else if (rule.name == QStringLiteral("count")) {
                    const auto [subject, property] = countSlot(core);
                    memory.subject = subject;
                    memory.property = property;
                } else if (rule.name == QStringLiteral("quantity") || rule.name == QStringLiteral("moved") || rule.name == QStringLiteral("schedule")
                           || rule.name == QStringLiteral("manager")) {
                    const auto [subject, property] = rule.name == QStringLiteral("quantity") ? quantitySlot(core)
                        : rule.name == QStringLiteral("moved")                              ? movedSlot(core)
                        : rule.name == QStringLiteral("schedule")                           ? scheduleSlot(core)
                                                                                            : managerSlot(core);
                    memory.subject = subject;
                    memory.property = property;
                } else {
                    memory.subject = subjectOf(core);
                }
                if (rule.kind == Kind::working && memory.subject.isEmpty()) {
                    memory.subject = QStringLiteral("plan");
                }
                memory.content = statement;
                memory.statementType = statementTypeFor(rule.name, uncertain);
                memory.explicitRequest = rule.name == QStringLiteral("explicit");
                memory.origin = Origin::person;
                memory.importance = rule.importance;
                memory.confidence = uncertain ? 0.5 : 0.85;
                memory.validFrom = message.createdAt;
                memory.sources = {QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("chat-message")},
                    {QStringLiteral("chatId"), conversation.chatId},
                    {QStringLiteral("messageId"), message.id},
                }};
                result.append(candidate);
            }
        }
    }
    return result;
}

bool formationEnabled(CoreDatabase &database)
{
    return settings(database).value(QStringLiteral("memoryEnabled"), true).toBool();
}

void setFormationEnabled(CoreDatabase &database, bool enabled)
{
    if (enabled) {
        closePause(database);
    } else {
        openPause(database);
    }
    QVariantMap values = settings(database);
    values.insert(QStringLiteral("memoryEnabled"), enabled);
    const QString json = QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(values)).toJson(QJsonDocument::Compact));
    database.prepare(QStringLiteral("INSERT INTO user_profile (id, settings_json) VALUES (1, ?1) ON CONFLICT(id) DO UPDATE SET settings_json = ?1"))
        .bind(1, json)
        .run();
}

namespace
{
// The conversation's title, as memory material. It is the person's, but
// it can name what a withheld message said ("Odo Venn handover"): left out
// when it shares a content word with one. Lexical, so a paraphrase is not
// caught (MEMORY.md, "Forgetting"). The placeholder title says nothing.
QString usableTitle(CoreDatabase &database, const QString &chatId, const QString &title)
{
    if (title.trimmed().isEmpty() || title.trimmed().compare(QStringLiteral("New Chat"), Qt::CaseInsensitive) == 0) {
        return {};
    }
    const QStringList titleTerms = queryTerms(title);
    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral("SELECT msg.content FROM messages msg WHERE msg.chat_id = ? AND %1")
                                                   .arg(withheldMessageSql(QStringLiteral("msg.id"))))
                                      .bind(1, chatId)
                                      .all()) {
        const QStringList withheld = queryTerms(row.value(QStringLiteral("content")).toString());
        if (std::any_of(titleTerms.cbegin(), titleTerms.cend(), [&](const QString &term) { return withheld.contains(term); })) {
            return {};
        }
    }
    return title;
}
}

Batch collect(CoreDatabase &database, const QString &chatId)
{
    Batch batch;
    batch.chatId = chatId;
    if (!formationEnabled(database)) {
        // Remembering is off: a pause is open, and what is written now
        // stays out for good unless the person includes it later.
        return batch;
    }
    const auto chat = database.prepare(QStringLiteral("SELECT id, title, library_id FROM chats WHERE id = ?")).bind(1, chatId).one();
    if (!chat) {
        return batch;
    }
    // Written while remembering was off: never read. Marked so they aren't
    // looked at again; including the pause clears the mark.
    database.prepare(QStringLiteral("UPDATE messages SET memory_read_at = ? WHERE id IN (SELECT msg.id FROM messages msg "
                                    "WHERE msg.chat_id = ? AND msg.memory_read_at IS NULL AND NOT %1)")
                         .arg(outsidePausesSql()))
        .bindAll({nowIso(), chatId})
        .run();
    // Only messages not read yet: a long conversation is not read again
    // after every reply.
    auto statement = database.prepare(QStringLiteral(
        "SELECT msg.id, msg.role, msg.content, msg.created_at, msg.agent_id, msg.hat_id FROM messages msg "
        "WHERE msg.chat_id = ? AND msg.status = 'complete' AND msg.memory_read_at IS NULL AND %1 AND NOT %2 ORDER BY msg.created_at, msg.rowid"
    ).arg(outsidePausesSql(), withheldMessageSql(QStringLiteral("msg.id"))));
    statement.bind(1, chatId);
    const QList<QVariantMap> rows = statement.all();

    // Group by owner (Agent, Hat): a conversation that changed Hat forms
    // each part's memories under its own Hat.
    QHash<QString, int> index;
    for (const QVariantMap &row : rows) {
        const QString id = row.value(QStringLiteral("id")).toString();
        batch.messageIds.append(id);
        const QString agentId = row.value(QStringLiteral("agent_id")).toString();
        const QString hatId = row.value(QStringLiteral("hat_id")).toString();
        if (agentId.isEmpty() || hatId.isEmpty() || hatId == QStringLiteral("none")) {
            continue; // no owner: nothing is formed from it
        }
        ++batch.owned;
        const QString key = agentId + QLatin1Char('|') + hatId;
        if (!index.contains(key)) {
            index.insert(key, static_cast<int>(batch.owners.size()));
            Conversation conversation;
            conversation.chatId = chatId;
            conversation.title = usableTitle(database, chatId, chat->value(QStringLiteral("title")).toString());
            conversation.agentId = agentId;
            conversation.hatId = hatId;
            conversation.libraryId = chat->value(QStringLiteral("library_id")).toString();
            batch.owners.append(conversation);
        }
        batch.owners[index.value(key)].messages.append(Message{id, row.value(QStringLiteral("role")).toString(), row.value(QStringLiteral("content")).toString(),
                                                               row.value(QStringLiteral("created_at")).toString()});
    }
    return batch;
}

FormationResult store(CoreDatabase &database, const Batch &batch, const QList<QList<Candidate>> &candidates)
{
    FormationResult result;
    if (batch.messageIds.isEmpty()) {
        return result;
    }
    const QString now = nowIso();
    // What each message said when it was read: a model's answer may arrive
    // after the person changed something.
    QHash<QString, QString> readAs;
    for (const Conversation &conversation : batch.owners) {
        for (const Message &message : conversation.messages) {
            readAs.insert(message.id, message.content);
        }
    }
    database.transaction([&]() {
        // Checked again at commit (MEMORY.md, "Late answers"): remembering
        // turned off, or the conversation deleted or moved to another
        // Library, stores nothing and leaves the messages unread for the
        // next pass to judge afresh.
        if (!formationEnabled(database)) {
            return;
        }
        const auto chat = database.prepare(QStringLiteral("SELECT library_id FROM chats WHERE id = ?")).bind(1, batch.chatId).one();
        if (!chat) {
            return;
        }
        for (const Conversation &conversation : batch.owners) {
            if (chat->value(QStringLiteral("library_id")).toString() != conversation.libraryId) {
                return;
            }
        }
        // A source must still exist, read as it did, be outside every
        // pause and not be withheld (a memory from it forgotten, archived
        // or rejected meanwhile).
        auto stillValid = database.prepare(QStringLiteral(
            "SELECT msg.content FROM messages msg WHERE msg.id = ? AND msg.status = 'complete' AND %1 AND NOT %2"
        ).arg(outsidePausesSql(), withheldMessageSql(QStringLiteral("msg.id"))));
        for (qsizetype owner = 0; owner < batch.owners.size(); ++owner) {
            const Conversation &conversation = batch.owners.at(owner);
            for (const Candidate &candidate : candidates.value(owner)) {
                bool sourcesValid = true;
                for (const QVariant &source : candidate.memory.sources) {
                    const QString messageId = source.toMap().value(QStringLiteral("messageId")).toString();
                    if (messageId.isEmpty()) {
                        continue;
                    }
                    stillValid.reset();
                    stillValid.bind(1, messageId);
                    const auto row = stillValid.one();
                    if (!row || (readAs.contains(messageId) && row->value(QStringLiteral("content")).toString() != readAs.value(messageId))) {
                        sourcesValid = false;
                    }
                }
                if (!sourcesValid) {
                    ++result.skipped;
                    continue;
                }
                const Remembered remembered = remember(database, candidate.memory);
                if (remembered.outcome == QStringLiteral("merged")) {
                    ++result.merged;
                } else if (remembered.outcome == QStringLiteral("created") || remembered.outcome == QStringLiteral("superseded")) {
                    ++result.created;
                } else {
                    ++result.skipped;
                    continue;
                }
                result.superseded += remembered.supersededIds.size();
                result.memoryIds.append(remembered.memory.value(QStringLiteral("id")).toString());
            }
            refreshEpisode(database, conversation);
        }
        // A message deleted while a model read it is simply gone; one
        // edited since is left unread, to be read as it is now.
        for (const QString &id : batch.messageIds) {
            database.prepare(QStringLiteral("UPDATE messages SET memory_read_at = ? WHERE id = ? AND memory_read_at IS NULL AND (? = 0 OR content = ?)"))
                .bindAll({now, id, readAs.contains(id) ? 1 : 0, readAs.value(id)})
                .run();
        }
        result.read = batch.owned;
    });
    return result;
}

FormationResult formFromChat(CoreDatabase &database, const QString &chatId)
{
    const Batch batch = collect(database, chatId);
    QList<QList<Candidate>> candidates;
    for (const Conversation &conversation : batch.owners) {
        candidates.append(extract(conversation));
    }
    return store(database, batch, candidates);
}

void refreshEpisode(CoreDatabase &database, const Conversation &conversation)
{
    // The conversation's opening message (outside pauses) and its latest
    // decisions, from what is stored: nothing is read twice.
    auto opening = database.prepare(QStringLiteral(
        "SELECT msg.id, msg.content, msg.created_at FROM messages msg WHERE msg.chat_id = ? AND msg.role = 'user' AND msg.status = 'complete' "
        "AND msg.agent_id = ? AND msg.hat_id = ? AND %1 AND NOT %2 ORDER BY msg.created_at, msg.rowid LIMIT 1"
    ).arg(outsidePausesSql(), withheldMessageSql(QStringLiteral("msg.id"))));
    opening.bindAll({conversation.chatId, conversation.agentId, conversation.hatId});
    const auto first = opening.one();
    NewMemory memory;
    memory.kind = Kind::episodic;
    memory.scope = Scope::agent;
    memory.agentId = conversation.agentId;
    memory.hatId = conversation.hatId;
    memory.libraryId = conversation.libraryId;
    memory.subject = QStringLiteral("conversation ") + conversation.chatId;
    memory.derived = true;
    if (!first) {
        // Nothing left to quote: the summary goes (refreshSummary removes
        // one it may not keep).
        (void)refreshSummary(database, memory);
        return;
    }
    const int messages = database
                             .prepare(QStringLiteral(
                                 "SELECT COUNT(*) FROM (SELECT 1 FROM messages WHERE chat_id = ? AND agent_id = ? AND hat_id = ? AND status = 'complete' LIMIT 2)"
                             ))
                             .bindAll({conversation.chatId, conversation.agentId, conversation.hatId})
                             .scalar()
                             .toInt();
    if (messages < 2) {
        return;
    }
    QStringList outcomes;
    QVariantList sources{QVariantMap{
        {QStringLiteral("type"), QStringLiteral("chat-message")},
        {QStringLiteral("chatId"), conversation.chatId},
        {QStringLiteral("messageId"), first->value(QStringLiteral("id"))},
    }};
    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral(
                                          "SELECT DISTINCT m.id, m.content, ms.source_id FROM memories m JOIN memory_sources ms ON ms.memory_id = m.id "
                                          "WHERE ms.source_type = 'chat-message' AND ms.chat_id = ? AND m.agent_id = ? AND IFNULL(m.hat_id, '') = ? "
                                          "AND m.status = 'active' AND m.review_status <> 'rejected' AND m.kind <> 'episodic' AND m.statement_type = 'decision' "
                                          "ORDER BY m.valid_from DESC, m.id LIMIT 3"
                                      ))
                                      .bindAll({conversation.chatId, conversation.agentId, conversation.hatId})
                                      .all()) {
        outcomes.prepend(row.value(QStringLiteral("content")).toString().left(140));
        sources.append(QVariantMap{
            {QStringLiteral("type"), QStringLiteral("chat-message")},
            {QStringLiteral("chatId"), conversation.chatId},
            {QStringLiteral("messageId"), row.value(QStringLiteral("source_id"))},
        });
    }
    const QString title = usableTitle(database, conversation.chatId, conversation.title);
    const QString text = episode(first->value(QStringLiteral("created_at")).toString().left(10), title,
                                 first->value(QStringLiteral("content")).toString(), outcomes);
    memory.content = text;
    memory.statementType = StatementType::observation;
    memory.origin = Origin::summary;
    memory.importance = 0.3;
    memory.confidence = 0.7;
    memory.validFrom = first->value(QStringLiteral("created_at")).toString();
    memory.sources = sources;
    refreshSummary(database, memory);
}

void refreshEpisodes(CoreDatabase &database, const QStringList &chatIds)
{
    for (const QString &chatId : QSet<QString>(chatIds.cbegin(), chatIds.cend())) {
        const auto chat = database.prepare(QStringLiteral("SELECT id, title, library_id FROM chats WHERE id = ?")).bind(1, chatId).one();
        if (!chat) {
            continue;
        }
        for (const QVariantMap &owner : database
                                            .prepare(QStringLiteral(
                                                "SELECT DISTINCT m.agent_id, IFNULL(m.hat_id, '') AS hat_id FROM memories m JOIN memory_sources ms ON ms.memory_id = m.id "
                                                "WHERE m.kind = 'episodic' AND m.derived = 1 AND ms.chat_id = ?"
                                            ))
                                            .bind(1, chatId)
                                            .all()) {
            Conversation conversation;
            conversation.chatId = chatId;
            conversation.title = chat->value(QStringLiteral("title")).toString();
            conversation.agentId = owner.value(QStringLiteral("agent_id")).toString();
            conversation.hatId = owner.value(QStringLiteral("hat_id")).toString();
            conversation.libraryId = chat->value(QStringLiteral("library_id")).toString();
            refreshEpisode(database, conversation);
        }
    }
}
}
