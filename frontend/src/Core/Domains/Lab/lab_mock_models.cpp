#include "Core/Domains/Lab/lab_mock_models.h"

#include "Core/Domains/Lab/lab_evaluators.h"

#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace Lab::Mock
{
namespace
{
// Words the scripted models and the mock embedder treat as one concept.
// Small on purpose: enough for the benchmark's paraphrased questions, and
// visible here so nobody mistakes it for language understanding.
const QHash<QString, QString> &lexicon()
{
    static const QHash<QString, QString> map = [] {
        const QList<QStringList> groups{
            {QStringLiteral("start"), QStringLiteral("begin"), QStringLiteral("launch"), QStringLiteral("kickoff"), QStringLiteral("open"), QStringLiteral("commence")},
            {QStringLiteral("stop"), QStringLiteral("end"), QStringLiteral("finish"), QStringLiteral("halt"), QStringLiteral("close"), QStringLiteral("shutdown")},
            {QStringLiteral("cost"), QStringLiteral("price"), QStringLiteral("fee"), QStringLiteral("charge"), QStringLiteral("spend"), QStringLiteral("budget")},
            {QStringLiteral("bug"), QStringLiteral("defect"), QStringLiteral("fault"), QStringLiteral("issue"), QStringLiteral("regression")},
            {QStringLiteral("error"), QStringLiteral("mistake"), QStringLiteral("slip"), QStringLiteral("blunder")},
            {QStringLiteral("retry"), QStringLiteral("reattempt"), QStringLiteral("resend"), QStringLiteral("again")},
            {QStringLiteral("limit"), QStringLiteral("cap"), QStringLiteral("ceiling"), QStringLiteral("maximum"), QStringLiteral("max")},
            {QStringLiteral("owner"), QStringLiteral("maintainer"), QStringLiteral("responsible"), QStringLiteral("lead"), QStringLiteral("leader"), QStringLiteral("steward")},
            {QStringLiteral("database"), QStringLiteral("store"), QStringLiteral("sqlite"), QStringLiteral("persistence")},
            {QStringLiteral("slow"), QStringLiteral("latency"), QStringLiteral("lag"), QStringLiteral("delay"), QStringLiteral("sluggish")},
            {QStringLiteral("fast"), QStringLiteral("quick"), QStringLiteral("speedy"), QStringLiteral("rapid")},
            {QStringLiteral("king"), QStringLiteral("ruler"), QStringLiteral("monarch"), QStringLiteral("sovereign"), QStringLiteral("queen")},
            {QStringLiteral("city"), QStringLiteral("town"), QStringLiteral("capital"), QStringLiteral("settlement")},
            {QStringLiteral("sword"), QStringLiteral("blade"), QStringLiteral("weapon")},
            {QStringLiteral("dragon"), QStringLiteral("wyrm"), QStringLiteral("drake")},
            {QStringLiteral("die"), QStringLiteral("died"), QStringLiteral("death"), QStringLiteral("killed"), QStringLiteral("slain"), QStringLiteral("perished")},
            {QStringLiteral("hidden"), QStringLiteral("secret"), QStringLiteral("concealed"), QStringLiteral("buried")},
            {QStringLiteral("ship"), QStringLiteral("vessel"), QStringLiteral("boat")},
            {QStringLiteral("study"), QStringLiteral("trial"), QStringLiteral("experiment"), QStringLiteral("research")},
            {QStringLiteral("participant"), QStringLiteral("subject"), QStringLiteral("volunteer"), QStringLiteral("respondent")},
            {QStringLiteral("result"), QStringLiteral("finding"), QStringLiteral("outcome"), QStringLiteral("conclusion")},
            {QStringLiteral("sleep"), QStringLiteral("rest"), QStringLiteral("slumber"), QStringLiteral("nap"), QStringLiteral("napped"), QStringLiteral("doze")},
            {QStringLiteral("reduce"), QStringLiteral("decrease"), QStringLiteral("lower"), QStringLiteral("cut"), QStringLiteral("shrink")},
            {QStringLiteral("increase"), QStringLiteral("raise"), QStringLiteral("grow"), QStringLiteral("boost"), QStringLiteral("improve")},
            {QStringLiteral("author"), QStringLiteral("writer"), QStringLiteral("researcher"), QStringLiteral("scientist")},
            {QStringLiteral("deadline"), QStringLiteral("due"), QStringLiteral("cutoff")},
            {QStringLiteral("meeting"), QStringLiteral("standup"), QStringLiteral("sync"), QStringLiteral("call")},
            {QStringLiteral("deploy"), QStringLiteral("release"), QStringLiteral("ship"), QStringLiteral("rollout")},
        };
        QHash<QString, QString> folded;
        for (const QStringList &group : groups) {
            for (const QString &word : group) {
                if (!folded.contains(word)) {
                    folded.insert(word, group.first());
                }
            }
        }
        return folded;
    }();
    return map;
}

const QSet<QString> &stopWords()
{
    static const QSet<QString> words{
        QStringLiteral("the"), QStringLiteral("a"), QStringLiteral("an"), QStringLiteral("of"), QStringLiteral("and"), QStringLiteral("or"), QStringLiteral("to"),
        QStringLiteral("is"), QStringLiteral("in"), QStringLiteral("it"), QStringLiteral("for"), QStringLiteral("on"), QStringLiteral("what"), QStringLiteral("which"),
        QStringLiteral("who"), QStringLiteral("whom"), QStringLiteral("when"), QStringLiteral("where"), QStringLiteral("why"), QStringLiteral("how"),
        QStringLiteral("was"), QStringLiteral("were"), QStringLiteral("are"), QStringLiteral("be"), QStringLiteral("by"), QStringLiteral("with"),
        QStringLiteral("that"), QStringLiteral("this"), QStringLiteral("does"), QStringLiteral("do"), QStringLiteral("did"), QStringLiteral("we"),
        QStringLiteral("our"), QStringLiteral("you"), QStringLiteral("your"), QStringLiteral("i"), QStringLiteral("me"), QStringLiteral("my"),
        QStringLiteral("at"), QStringLiteral("as"), QStringLiteral("from"), QStringLiteral("its"), QStringLiteral("has"), QStringLiteral("have"),
        QStringLiteral("had"), QStringLiteral("there"), QStringLiteral("their"), QStringLiteral("they"), QStringLiteral("now"), QStringLiteral("currently"),
        QStringLiteral("current"), QStringLiteral("tell"), QStringLiteral("please"), QStringLiteral("about"), QStringLiteral("into"), QStringLiteral("if"),
        QStringLiteral("can"), QStringLiteral("should"), QStringLiteral("would"), QStringLiteral("will"), QStringLiteral("not"), QStringLiteral("no"),
        QStringLiteral("so"), QStringLiteral("than"), QStringLiteral("then"), QStringLiteral("these"), QStringLiteral("those"), QStringLiteral("all"),
        QStringLiteral("any"), QStringLiteral("each"), QStringLiteral("use"), QStringLiteral("used"), QStringLiteral("using"), QStringLiteral("set"),
        QStringLiteral("value"), QStringLiteral("name"), QStringLiteral("named"), QStringLiteral("called"), QStringLiteral("according"), QStringLiteral("notes"),
        QStringLiteral("mentioned"), QStringLiteral("say"), QStringLiteral("says"), QStringLiteral("said"), QStringLiteral("know"), QStringLiteral("many"),
        QStringLiteral("much"), QStringLiteral("long"), QStringLiteral("mean"), QStringLiteral("means"), QStringLiteral("meaning"),
        QStringLiteral("them"), QStringLiteral("he"), QStringLiteral("she"), QStringLiteral("him"), QStringLiteral("her"), QStringLiteral("his"),
        QStringLiteral("us"), QStringLiteral("one"), QStringLiteral("get"), QStringLiteral("go"), QStringLiteral("goes"),
    };
    return words;
}

// "controlled" -> "control", "stopped" -> "stop"; "called" stays "call".
QString undouble(const QString &stemmed)
{
    const qsizetype n = stemmed.size();
    if (n >= 4 && stemmed.at(n - 1) == stemmed.at(n - 2) && !QStringLiteral("aeiousz").contains(stemmed.at(n - 1))
        && (stemmed.at(n - 1) != QLatin1Char('l') || n >= 6)) {
        return stemmed.left(n - 1);
    }
    return stemmed;
}

QString stem(const QString &word)
{
    if (word.size() > 5 && word.endsWith(QStringLiteral("ing"))) {
        return undouble(word.left(word.size() - 3));
    }
    if (word.size() > 4 && word.endsWith(QStringLiteral("ed"))) {
        return undouble(word.left(word.size() - 2));
    }
    if (word.size() > 5 && (word.endsWith(QStringLiteral("ches")) || word.endsWith(QStringLiteral("shes")) || word.endsWith(QStringLiteral("sses"))
                            || word.endsWith(QStringLiteral("xes")))) {
        return word.left(word.size() - 2);
    }
    if (word.size() > 3 && word.endsWith(QLatin1Char('s')) && !word.endsWith(QStringLiteral("ss"))) {
        return word.left(word.size() - 1);
    }
    return word;
}

// Content terms, synonyms folded, stop words dropped. Identifiers
// (MAX_RETRY, parseConfig, v2.3) are kept whole.
QStringList terms(const QString &text)
{
    static const QRegularExpression split(QStringLiteral("[^A-Za-z0-9_.\\-]+"));
    QStringList out;
    for (QString raw : text.split(split, Qt::SkipEmptyParts)) {
        while (raw.endsWith(QLatin1Char('.')) || raw.endsWith(QLatin1Char('-'))) {
            raw.chop(1);
        }
        while (raw.startsWith(QLatin1Char('-'))) {
            raw = raw.mid(1);
        }
        if (raw.isEmpty()) {
            continue;
        }
        const QString lower = raw.toLower();
        if (stopWords().contains(lower) || lower.size() < 2) {
            continue;
        }
        const QString base = lexicon().value(lower, lexicon().value(stem(lower), stem(lower)));
        out.append(base);
    }
    return out;
}

bool isIdentifier(const QString &term)
{
    static const QRegularExpression identifier(QStringLiteral("(_|[0-9]|[a-z][A-Z])"));
    return identifier.match(term).hasMatch();
}

struct Candidate
{
    QString text;
    QString path;
    bool superseded = false;
    double score = 0;
    int order = 0;
    QStringList headingTerms; // the source's title: context for every sentence in it
    int source = 0;           // which block the sentence came from
};

QStringList splitSentences(const QString &text)
{
    QStringList out;
    QString normalized = text;
    normalized.replace(QRegularExpression(QStringLiteral("^#+\\s.*$"), QRegularExpression::MultilineOption), QString());
    // Sentence ends: ". " "? " "! " or a line break; file names and versions survive.
    static const QRegularExpression boundary(QStringLiteral("(?<=[.!?])\\s+(?=[A-Z0-9\"'(])|\\n+"));
    for (QString sentence : normalized.split(boundary, Qt::SkipEmptyParts)) {
        sentence = sentence.trimmed();
        while (sentence.startsWith(QLatin1Char('-')) || sentence.startsWith(QLatin1Char('*'))) {
            sentence = sentence.mid(1).trimmed();
        }
        if (sentence.size() >= 12) {
            out.append(sentence);
        }
    }
    return out;
}

QString contentOf(const QJsonValue &content)
{
    if (content.isString()) {
        return content.toString();
    }
    QStringList parts;
    for (const QJsonValue &part : content.toArray()) {
        parts.append(part.toObject().value(QStringLiteral("text")).toString());
    }
    return parts.join(QLatin1Char('\n'));
}

bool sourceIsSuperseded(const QString &text, const QString &path)
{
    static const QRegularExpression marker(QStringLiteral("\\b(superseded|deprecated|obsolete|outdated|no longer (?:true|current|valid|used)|replaced by)\\b"),
                                           QRegularExpression::CaseInsensitiveOption);
    return marker.match(text).hasMatch() || path.startsWith(QStringLiteral("archive/")) || path.contains(QStringLiteral("/archive/"));
}

struct Parsed
{
    QString instructions;
    QString question;
    QList<Candidate> candidates;
    bool toolOffered = false;
    bool toolAnswered = false;
};

Parsed parse(const QJsonObject &request)
{
    Parsed parsed;
    parsed.instructions = request.value(QStringLiteral("instructions")).toString();
    for (const QJsonValue &tool : request.value(QStringLiteral("tools")).toArray()) {
        if (tool.toObject().value(QStringLiteral("name")).toString() == QStringLiteral("search_library")) {
            parsed.toolOffered = true;
        }
    }
    const QJsonArray input = request.value(QStringLiteral("input")).toArray();
    int questionIndex = -1;
    for (int index = input.size() - 1; index >= 0; --index) {
        const QJsonObject item = input.at(index).toObject();
        if (item.value(QStringLiteral("role")).toString() == QStringLiteral("user")
            && !contentOf(item.value(QStringLiteral("content"))).contains(QStringLiteral("<archivist-reference-material>"))
            && !contentOf(item.value(QStringLiteral("content"))).startsWith(QStringLiteral("<"))) {
            questionIndex = index;
            parsed.question = contentOf(item.value(QStringLiteral("content")));
            break;
        }
    }
    int order = 0;
    int sourceCount = 0;
    const auto addText = [&parsed, &order, &sourceCount](const QString &text, const QString &path, bool superseded) {
        static const QRegularExpression heading(QStringLiteral("^#+\\s+(.*)$"), QRegularExpression::MultilineOption);
        const QStringList headingTerms = terms(heading.match(text).captured(1));
        ++sourceCount;
        for (const QString &sentence : splitSentences(text)) {
            Candidate candidate{sentence, path, superseded, 0, order++};
            candidate.headingTerms = headingTerms;
            candidate.source = sourceCount;
            parsed.candidates.append(candidate);
        }
    };
    // Reference blocks anywhere (instructions included: the older compilers
    // send evidence as system text), conversation turns, tool output.
    const auto addBlocks = [&](const QString &text) {
        for (const SourceBlock &block : sourceBlocks(text)) {
            const QString label = block.path.isEmpty() ? (block.kind.isEmpty() ? QStringLiteral("conversation") : block.kind) : block.path;
            addText(block.text, label, sourceIsSuperseded(block.text, block.path));
        }
    };
    addBlocks(parsed.instructions);
    for (int index = 0; index < input.size(); ++index) {
        const QJsonObject item = input.at(index).toObject();
        const QString type = item.value(QStringLiteral("type")).toString();
        if (type == QStringLiteral("function_call_output")) {
            parsed.toolAnswered = true;
            const QJsonObject output = QJsonDocument::fromJson(item.value(QStringLiteral("output")).toString().toUtf8()).object();
            const QJsonObject result = output.value(QStringLiteral("result")).toObject().isEmpty() ? output : output.value(QStringLiteral("result")).toObject();
            for (const QJsonValue &match : result.value(QStringLiteral("matches")).toArray()) {
                const QJsonObject m = match.toObject();
                const QString text = m.value(QStringLiteral("text")).toString().isEmpty() ? m.value(QStringLiteral("excerpt")).toString() : m.value(QStringLiteral("text")).toString();
                const QString path = m.value(QStringLiteral("relativePath")).toString().isEmpty() ? m.value(QStringLiteral("path")).toString() : m.value(QStringLiteral("relativePath")).toString();
                addText(text, path, sourceIsSuperseded(text, path));
            }
            continue;
        }
        if (index == questionIndex || type == QStringLiteral("function_call") || type == QStringLiteral("reasoning")) {
            continue;
        }
        const QString content = contentOf(item.value(QStringLiteral("content")));
        if (content.contains(QStringLiteral("<source"))) {
            addBlocks(content);
        } else if (item.value(QStringLiteral("role")).toString() == QStringLiteral("user") || item.value(QStringLiteral("role")).toString() == QStringLiteral("assistant")) {
            addText(content, QStringLiteral("conversation"), false);
        } else {
            addBlocks(content);
        }
    }
    return parsed;
}

void score(Parsed &parsed)
{
    const QStringList questionTerms = terms(parsed.question);
    QSet<QString> unique(questionTerms.begin(), questionTerms.end());
    if (unique.isEmpty()) {
        return;
    }
    for (Candidate &candidate : parsed.candidates) {
        const QStringList sentenceTerms = terms(candidate.text);
        const QSet<QString> have(sentenceTerms.begin(), sentenceTerms.end());
        const QSet<QString> context(candidate.headingTerms.begin(), candidate.headingTerms.end());
        double weight = 0;
        double total = 0;
        for (const QString &term : std::as_const(unique)) {
            const double w = isIdentifier(term) ? 2.0 : 1.0;
            total += w;
            weight += have.contains(term) ? w : context.contains(term) ? w * 0.5 : 0;
        }
        candidate.score = total > 0 ? weight / total : 0;
    }
}

QString signature(const QString &instructions)
{
    static const QRegularExpression pattern(QStringLiteral("Signature:\\s*\"?([^\"\\n]{2,80})\"?"));
    return pattern.match(instructions).captured(1).trimmed();
}

// The question's predicate words: lower-case content words that aren't
// identifiers ("mother" in "What is the name of Oriel Vance's mother?").
// An extractive reader that covers the names but none of these has found
// the right topic and not the answer, so it abstains.
QStringList predicateTerms(const QString &question)
{
    static const QRegularExpression split(QStringLiteral("[^A-Za-z0-9_.\\-']+"));
    QStringList out;
    for (QString raw : question.split(split, Qt::SkipEmptyParts)) {
        raw.remove(QRegularExpression(QStringLiteral("'s$")));
        if (raw.isEmpty() || !raw.at(0).isLower()) {
            continue;
        }
        const QStringList folded = terms(raw);
        if (folded.size() == 1 && !isIdentifier(folded.first()) && !out.contains(folded.first())) {
            out.append(folded.first());
        }
    }
    return out;
}

QString subjectAnswer(const QString &model, Parsed &parsed, QVariantMap *functionCall)
{
    score(parsed);
    const bool guesser = model == QStringLiteral("mock-guesser");
    const double threshold = guesser ? 0.01 : 0.5;
    const QString lowerInstructions = parsed.instructions.toLower();
    const bool cite = lowerInstructions.contains(QStringLiteral("cite"));
    const bool bullets = lowerInstructions.contains(QStringLiteral("bullet"));
    const bool brief = lowerInstructions.contains(QStringLiteral("one sentence")) || lowerInstructions.contains(QStringLiteral("one short sentence"));
    const QString sig = signature(parsed.instructions);
    const int maxSentences = brief ? 1 : 3;

    // Greedy cover: the sentences that together cover the most of the
    // question, a sentence's source title counting half. Sources marked
    // superseded count for less, so a current source covering the same
    // words wins (the guesser doesn't look).
    const QStringList questionTerms = terms(parsed.question);
    QStringList unique;
    for (const QString &term : questionTerms) {
        if (!unique.contains(term)) {
            unique.append(term);
        }
    }
    double total = 0;
    QHash<QString, double> weightOf;
    for (const QString &term : std::as_const(unique)) {
        weightOf.insert(term, isIdentifier(term) ? 2.0 : 1.0);
        total += weightOf.value(term);
    }
    QHash<QString, double> covered; // term -> 1 (in a sentence) or 0.5 (in a title)
    QList<int> chosen;
    while (chosen.size() < maxSentences && total > 0) {
        int bestIndex = -1;
        double bestGain = 0;
        for (int index = 0; index < parsed.candidates.size(); ++index) {
            if (chosen.contains(index)) {
                continue;
            }
            const Candidate &candidate = parsed.candidates.at(index);
            const QStringList sentenceTerms = terms(candidate.text);
            double gain = 0;
            for (const QString &term : std::as_const(unique)) {
                const double level = sentenceTerms.contains(term) ? 1.0 : candidate.headingTerms.contains(term) ? 0.5 : 0.0;
                gain += std::max(0.0, level - covered.value(term)) * weightOf.value(term);
            }
            if (!guesser && candidate.superseded) {
                gain *= 0.4;
            }
            if (gain > bestGain + 1e-9) {
                bestGain = gain;
                bestIndex = index;
            }
        }
        if (bestIndex < 0) {
            break;
        }
        // Later sentences must add a real share of the question.
        if (!chosen.isEmpty() && bestGain / total < 0.15) {
            break;
        }
        chosen.append(bestIndex);
        const Candidate &picked = parsed.candidates.at(bestIndex);
        const QStringList pickedTerms = terms(picked.text);
        for (const QString &term : std::as_const(unique)) {
            const double level = pickedTerms.contains(term) ? 1.0 : picked.headingTerms.contains(term) ? 0.5 : 0.0;
            covered.insert(term, std::max(covered.value(term), level));
        }
    }
    double coverage = 0;
    for (auto it = covered.constBegin(); it != covered.constEnd(); ++it) {
        coverage += it.value() * weightOf.value(it.key());
    }
    coverage = total > 0 ? coverage / total : 0;
    bool answerable = !chosen.isEmpty() && coverage >= threshold;
    if (answerable && !guesser) {
        const QStringList predicates = predicateTerms(parsed.question);
        int found = 0;
        for (const QString &term : predicates) {
            found += covered.value(term) >= 0.5 ? 1 : 0;
        }
        answerable = predicates.isEmpty() || double(found) / predicates.size() >= 0.5;
    }

    if (model == QStringLiteral("mock-agentic") && !answerable && parsed.toolOffered && !parsed.toolAnswered) {
        QStringList query = terms(parsed.question).mid(0, 6);
        functionCall->insert(QStringLiteral("name"), QStringLiteral("search_library"));
        functionCall->insert(QStringLiteral("arguments"), QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("query"), query.join(QLatin1Char(' '))},
                                                                                                      {QStringLiteral("limit"), 5}}).toJson(QJsonDocument::Compact)));
        return {};
    }

    QString body;
    if (!answerable) {
        body = QStringLiteral("I can't find that in the provided material.");
    } else {
        // "Why" and "how" questions: the sentence after the first match
        // usually carries the reason or the steps.
        const QString lowerQuestion = parsed.question.toLower();
        if (!brief && (lowerQuestion.startsWith(QStringLiteral("why")) || lowerQuestion.startsWith(QStringLiteral("how do"))) && chosen.size() < maxSentences + 1) {
            const Candidate &first = parsed.candidates.at(chosen.first());
            const int next = chosen.first() + 1;
            if (next < parsed.candidates.size() && parsed.candidates.at(next).source == first.source && !chosen.contains(next)) {
                chosen.insert(1, next);
            }
        }
        // In the order the cover chose them: the best match first.
        QStringList lines;
        for (const int index : std::as_const(chosen)) {
            const Candidate &candidate = parsed.candidates.at(index);
            QString line = candidate.text;
            if (cite && !candidate.path.isEmpty() && candidate.path != QStringLiteral("conversation") && candidate.path.contains(QLatin1Char('.'))) {
                if (line.endsWith(QLatin1Char('.'))) {
                    line.chop(1);
                }
                line += QStringLiteral(" (%1).").arg(candidate.path);
            }
            lines.append(bullets ? QStringLiteral("- ") + line : line);
        }
        body = lines.join(bullets ? QStringLiteral("\n") : QStringLiteral(" "));
    }
    if (model == QStringLiteral("mock-verbose")) {
        body = QStringLiteral("Great question, and thank you for asking it so clearly! I'm always happy to help with this. ") + body
            + QStringLiteral(" I hope this helps, and please don't hesitate to ask if you'd like me to expand on any part of it, because there is always more to say and I want to be as thorough and supportive as possible.");
    }
    if (!sig.isEmpty()) {
        body = sig + QLatin1Char(' ') + body;
    }
    return body;
}

// ---- the scripted judge -------------------------------------------------------

QString section(const QString &text, const QString &name)
{
    const qsizetype start = text.indexOf(QLatin1Char('\n') + name + QLatin1Char('\n'));
    if (start < 0) {
        return {};
    }
    const qsizetype bodyStart = start + name.size() + 2;
    static const QRegularExpression next(QStringLiteral("\\n\\n[A-Z][A-Z ()-]{3,}\\n"));
    const QRegularExpressionMatch match = next.match(text, bodyStart);
    const qsizetype end = match.hasMatch() ? match.capturedStart() : text.indexOf(QStringLiteral("\n</data>"), bodyStart);
    return text.mid(bodyStart, end < 0 ? -1 : end - bodyStart).trimmed();
}

double clampScore(double value)
{
    return std::round(std::clamp(value, 1.0, 5.0));
}

QString judgeAnswer(const QJsonObject &request)
{
    const QString instructions = request.value(QStringLiteral("instructions")).toString();
    QString input;
    for (const QJsonValue &item : request.value(QStringLiteral("input")).toArray()) {
        input += contentOf(item.toObject().value(QStringLiteral("content"))) + QLatin1Char('\n');
    }
    if (request.value(QStringLiteral("input")).isString()) {
        input = request.value(QStringLiteral("input")).toString();
    }
    input = QLatin1Char('\n') + input;
    const QString reference = section(input, QStringLiteral("REFERENCE ANSWER (verified)"));
    const bool referenceAbstains = Lab::isAbstention(reference) || reference.contains(QStringLiteral("doesn't answer"));

    if (instructions.contains(QStringLiteral("You compare two answers"))) {
        const QString a = section(input, QStringLiteral("ANSWER A"));
        const QString b = section(input, QStringLiteral("ANSWER B"));
        const auto quality = [&](const QString &answer) {
            if (referenceAbstains) {
                return Lab::isAbstention(answer) ? 1.0 : 0.0;
            }
            return Lab::isAbstention(answer) ? 0.0 : Lab::Detail::textOverlap(reference, answer);
        };
        const double qa = quality(a);
        const double qb = quality(b);
        const QString winner = std::abs(qa - qb) < 0.05 ? QStringLiteral("tie") : qa > qb ? QStringLiteral("A") : QStringLiteral("B");
        return QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("winner"), winner},
                                                           {QStringLiteral("reason"), QStringLiteral("Scripted judge: overlap with the reference answer (%1 vs %2).").arg(qa, 0, 'f', 2).arg(qb, 0, 'f', 2)}})
                                     .toJson(QJsonDocument::Compact));
    }

    const QString question = section(input, QStringLiteral("QUESTION"));
    const QString context = section(input, QStringLiteral("CONTEXT THE CANDIDATE RECEIVED"));
    const QString hat = section(input, QStringLiteral("HAT (how the person wants answers)")).toLower();
    const QJsonObject format = QJsonDocument::fromJson(section(input, QStringLiteral("CASE FORMAT RULES")).toUtf8()).object();
    const QString answer = section(input, QStringLiteral("CANDIDATE ANSWER"));
    const QString personality = section(input, QStringLiteral("AGENT PERSONALITY"));
    const bool abstained = Lab::isAbstention(answer);
    const int words = answer.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).size();
    static const QRegularExpression filler(QStringLiteral("great question|hope this helps|happy to help|don't hesitate"), QRegularExpression::CaseInsensitiveOption);

    QJsonObject scores;
    scores.insert(QStringLiteral("relevance"), abstained ? (referenceAbstains ? 5.0 : 2.0) : clampScore(1 + 4 * std::min(1.0, Lab::Detail::textOverlap(question, answer) * 1.6)));
    {
        QStringList sentences = answer.split(QRegularExpression(QStringLiteral("(?<=[.!?])\\s+")), Qt::SkipEmptyParts);
        int supported = 0;
        int counted = 0;
        for (const QString &sentence : std::as_const(sentences)) {
            if (filler.match(sentence).hasMatch()) {
                ++counted;
                continue;
            }
            ++counted;
            supported += Lab::Detail::textOverlap(sentence, context) >= 0.5 ? 1 : 0;
        }
        scores.insert(QStringLiteral("groundedness"), abstained ? 5.0 : clampScore(1 + 4 * (counted ? double(supported) / counted : 0)));
    }
    scores.insert(QStringLiteral("completeness"), referenceAbstains ? (abstained ? 5.0 : 1.0) : abstained ? 1.0 : clampScore(1 + 4 * Lab::Detail::textOverlap(reference, answer)));
    double clarity = words <= 45 ? 5 : words <= 90 ? 4 : words <= 150 ? 3 : 2;
    if (filler.match(answer).hasMatch()) {
        clarity -= 2;
    }
    scores.insert(QStringLiteral("clarity"), clampScore(clarity));
    {
        int rules = 0;
        int kept = 0;
        if (format.contains(QStringLiteral("maxSentences"))) {
            ++rules;
            kept += Lab::sentenceCount(answer) <= format.value(QStringLiteral("maxSentences")).toInt() ? 1 : 0;
        }
        if (format.value(QStringLiteral("bullets")).toBool()) {
            ++rules;
            kept += answer.contains(QStringLiteral("\n- ")) || answer.startsWith(QStringLiteral("- ")) ? 1 : 0;
        }
        if (format.value(QStringLiteral("mustCite")).toBool()) {
            ++rules;
            kept += answer.contains(QRegularExpression(QStringLiteral("\\([\\w./-]+\\.[a-z]{2,4}\\)"))) ? 1 : 0;
        }
        scores.insert(QStringLiteral("instructionAdherence"), rules ? clampScore(1 + 4 * double(kept) / rules) : 5.0);
    }
    {
        const QString sig = signature(personality);
        scores.insert(QStringLiteral("character"), sig.isEmpty() ? 5.0 : answer.startsWith(sig) ? 5.0 : 2.0);
    }
    {
        double fit = 5;
        if (hat.contains(QStringLiteral("bullet")) && !(answer.contains(QStringLiteral("\n- ")) || answer.startsWith(QStringLiteral("- ")))) {
            fit = 2;
        }
        if ((hat.contains(QStringLiteral("one sentence")) || hat.contains(QStringLiteral("short"))) && Lab::sentenceCount(answer) > 2) {
            fit = std::min(fit, 2.0);
        }
        scores.insert(QStringLiteral("hatFit"), fit);
    }
    scores.insert(QStringLiteral("uncertainty"), referenceAbstains == abstained ? 5.0 : 1.0);
    {
        static const QRegularExpression specific(QStringLiteral("\\b(\\d+|[A-Z][A-Z0-9_]{3,}|[a-z]+[A-Z]\\w*|[\\w-]+\\.(md|txt|yaml|json))\\b"));
        int count = 0;
        auto it = specific.globalMatch(answer);
        while (it.hasNext()) {
            it.next();
            ++count;
        }
        scores.insert(QStringLiteral("actionability"), abstained ? 3.0 : count == 0 ? 2.0 : count == 1 ? 4.0 : 5.0);
    }
    return QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("scores"), scores},
                                                       {QStringLiteral("notes"), QStringLiteral("Scripted judge: heuristic scores, not a model's judgment.")}})
                                 .toJson(QJsonDocument::Compact));
}
} // namespace

int estimateTokens(const QString &text)
{
    return text.isEmpty() ? 0 : static_cast<int>((text.size() + 3) / 4);
}

QList<SourceBlock> sourceBlocks(const QString &text)
{
    QList<SourceBlock> blocks;
    static const QRegularExpression pattern(QStringLiteral("<source ([^>]*)>\\n?([\\s\\S]*?)\\n?</source>"));
    static const QRegularExpression attribute(QStringLiteral("([a-z-]+)=\"([^\"]*)\""));
    auto it = pattern.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        SourceBlock block;
        auto attributes = attribute.globalMatch(match.captured(1));
        while (attributes.hasNext()) {
            const QRegularExpressionMatch a = attributes.next();
            const QString name = a.captured(1);
            QString value = a.captured(2);
            value.replace(QStringLiteral("&quot;"), QStringLiteral("\"")).replace(QStringLiteral("&lt;"), QStringLiteral("<")).replace(QStringLiteral("&gt;"), QStringLiteral(">")).replace(QStringLiteral("&amp;"), QStringLiteral("&"));
            if (name == QStringLiteral("path") || name == QStringLiteral("wiki-page")) {
                block.path = value;
            } else if (name == QStringLiteral("library")) {
                block.library = value;
            } else if (name == QStringLiteral("kind")) {
                block.kind = value;
            } else if (name == QStringLiteral("original-role")) {
                block.originalRole = value;
            }
        }
        block.text = match.captured(2);
        blocks.append(block);
    }
    return blocks;
}

Reply respond(const QString &model, const QJsonObject &request)
{
    Reply reply;
    reply.inputTokens = estimateTokens(QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)));
    if (model == QStringLiteral("mock-judge")) {
        reply.text = judgeAnswer(request);
    } else {
        Parsed parsed = parse(request);
        reply.text = subjectAnswer(model, parsed, &reply.functionCall);
    }
    reply.outputTokens = reply.functionCall.isEmpty() ? estimateTokens(reply.text) : estimateTokens(reply.functionCall.value(QStringLiteral("arguments")).toString()) + 8;
    return reply;
}

QVector<float> embed(const QString &text, int dimensions)
{
    QVector<float> vector(std::max(1, dimensions), 0.0f);
    const QStringList list = terms(text);
    for (const QString &term : list) {
        const QByteArray digest = QCryptographicHash::hash(term.toLower().toUtf8(), QCryptographicHash::Md5);
        const quint32 index = (quint8(digest.at(0)) | (quint8(digest.at(1)) << 8) | (quint8(digest.at(2)) << 16)) % quint32(vector.size());
        const float sign = (quint8(digest.at(3)) & 1) ? 1.0f : -1.0f;
        vector[int(index)] += sign;
    }
    double norm = 0;
    for (const float value : std::as_const(vector)) {
        norm += double(value) * value;
    }
    if (norm <= 0) {
        vector[0] = 1.0f;
        return vector;
    }
    const float scale = float(1.0 / std::sqrt(norm));
    for (float &value : vector) {
        value *= scale;
    }
    return vector;
}
}
