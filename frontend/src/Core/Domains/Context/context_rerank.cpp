#include "context_rerank.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace
{
const QSet<QString> &stopWords()
{
    static const QSet<QString> words{
        QStringLiteral("the"), QStringLiteral("and"), QStringLiteral("that"), QStringLiteral("this"), QStringLiteral("with"),
        QStringLiteral("from"), QStringLiteral("what"), QStringLiteral("which"), QStringLiteral("when"), QStringLiteral("where"),
        QStringLiteral("who"), QStringLiteral("how"), QStringLiteral("does"), QStringLiteral("did"), QStringLiteral("are"),
        QStringLiteral("was"), QStringLiteral("were"), QStringLiteral("is"), QStringLiteral("our"), QStringLiteral("your"),
        QStringLiteral("for"), QStringLiteral("now"), QStringLiteral("currently"), QStringLiteral("current"), QStringLiteral("about"),
        QStringLiteral("tell"), QStringLiteral("please"), QStringLiteral("can"), QStringLiteral("you"), QStringLiteral("there"),
        QStringLiteral("have"), QStringLiteral("has"), QStringLiteral("will"), QStringLiteral("would"), QStringLiteral("should"),
        QStringLiteral("into"), QStringLiteral("they"), QStringLiteral("them"), QStringLiteral("its"), QStringLiteral("it"),
        QStringLiteral("in"), QStringLiteral("on"), QStringLiteral("at"), QStringLiteral("of"), QStringLiteral("to"), QStringLiteral("a"),
        QStringLiteral("an"), QStringLiteral("we"), QStringLiteral("do"), QStringLiteral("me"), QStringLiteral("my"), QStringLiteral("i"),
    };
    return words;
}

// Words that name the same thing in a question and an answer.
QString canonical(const QString &stem)
{
    static const QHash<QString, QString> same{
        {QStringLiteral("cost"), QStringLiteral("price")}, {QStringLiteral("costs"), QStringLiteral("price")},
        {QStringLiteral("price"), QStringLiteral("price")}, {QStringLiteral("costs"), QStringLiteral("price")},
        {QStringLiteral("lead"), QStringLiteral("lead")}, {QStringLiteral("leads"), QStringLiteral("lead")},
        {QStringLiteral("owns"), QStringLiteral("owner")}, {QStringLiteral("owner"), QStringLiteral("owner")},
    };
    return same.value(stem, stem);
}

QStringList words(const QString &text)
{
    static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{N}][\\p{L}\\p{N}+#.'-]*"));
    QStringList result;
    auto it = word.globalMatch(text.toLower());
    while (it.hasNext()) {
        QString token = it.next().captured(0);
        while (!token.isEmpty() && QStringLiteral(".'-").contains(token.back())) {
            token.chop(1);
        }
        if (!token.isEmpty()) {
            result.append(token);
        }
    }
    return result;
}

QSet<QString> contentStems(const QString &text)
{
    QSet<QString> result;
    for (const QString &token : words(text)) {
        if (token.size() < 2 || stopWords().contains(token)) {
            continue;
        }
        result.insert(canonical(token.left(5)));
    }
    return result;
}

QSet<QString> trigrams(const QString &text)
{
    const QStringList tokens = words(text);
    QSet<QString> result;
    for (qsizetype i = 0; i + 2 < tokens.size(); ++i) {
        result.insert(tokens.at(i) + QLatin1Char(' ') + tokens.at(i + 1) + QLatin1Char(' ') + tokens.at(i + 2));
    }
    if (result.isEmpty() && !tokens.isEmpty()) {
        result.insert(tokens.join(QLatin1Char(' ')));
    }
    return result;
}

double overlap(const QSet<QString> &a, const QSet<QString> &b)
{
    if (a.isEmpty() || b.isEmpty()) {
        return 0;
    }
    const qsizetype shared = QSet<QString>(a).intersect(b).size();
    return static_cast<double>(shared) / static_cast<double>(std::min(a.size(), b.size()));
}

bool sameSetting(const QString &a, const QString &b)
{
    // "market stall" and "farmers market stall" are one setting; "shop" and
    // "market stall" are not.
    const QSet<QString> left = contentStems(a);
    const QSet<QString> right = contentStems(b);
    return !QSet<QString>(left).intersect(right).isEmpty();
}
}

namespace Context::Rerank
{
bool isReranked(Kind kind)
{
    return kind == Kind::LibraryEvidence || kind == Kind::WikiKnowledge || kind == Kind::Memory;
}

QStringList settingsOf(const QString &text)
{
    // A place or setting: "in/at/on the <one to three words>", stopping at
    // punctuation, a verb-like word or another preposition. Times ("in the
    // morning") and abstractions ("in the end") aren't settings.
    static const QRegularExpression setting(
        QStringLiteral("\\b(?:in|at|on|inside|from)\\s+(?:the|our|my|a)\\s+((?:[\\p{L}][\\p{L}'-]*)(?:\\s+[\\p{L}][\\p{L}'-]*){0,2})"),
        QRegularExpression::CaseInsensitiveOption
    );
    static const QSet<QString> notSettings{
        QStringLiteral("morning"), QStringLiteral("evening"), QStringLiteral("afternoon"), QStringLiteral("end"), QStringLiteral("meantime"),
        QStringLiteral("past"), QStringLiteral("future"), QStringLiteral("moment"), QStringLiteral("beginning"), QStringLiteral("way"),
        QStringLiteral("long"), QStringLiteral("first"), QStringLiteral("same"), QStringLiteral("next"), QStringLiteral("last"),
        QStringLiteral("whole"), QStringLiteral("case"), QStringLiteral("list"), QStringLiteral("docs"), QStringLiteral("notes"),
        QStringLiteral("chat"), QStringLiteral("conversation"), QStringLiteral("library"), QStringLiteral("file"),
    };
    static const QSet<QString> stops{
        QStringLiteral("is"), QStringLiteral("are"), QStringLiteral("was"), QStringLiteral("will"), QStringLiteral("now"),
        QStringLiteral("and"), QStringLiteral("or"), QStringLiteral("for"), QStringLiteral("from"), QStringLiteral("since"),
        QStringLiteral("this"), QStringLiteral("that"), QStringLiteral("today"), QStringLiteral("cost"), QStringLiteral("costs"),
        QStringLiteral("has"), QStringLiteral("have"), QStringLiteral("in"), QStringLiteral("at"), QStringLiteral("on"),
        QStringLiteral("by"), QStringLiteral("with"), QStringLiteral("to"), QStringLiteral("of"), QStringLiteral("after"),
        QStringLiteral("before"), QStringLiteral("until"), QStringLiteral("starting"),
    };
    QStringList result;
    auto it = setting.globalMatch(text);
    while (it.hasNext()) {
        const QStringList parts = it.next().captured(1).toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        QStringList kept;
        for (const QString &part : parts) {
            if (stops.contains(part)) {
                break;
            }
            kept.append(part);
        }
        if (kept.isEmpty() || notSettings.contains(kept.first()) || notSettings.contains(kept.last())) {
            continue;
        }
        result.append(kept.join(QLatin1Char(' ')));
    }
    return result;
}

QList<Judgement> deterministic(const QString &request, const QList<SearchCandidate> &candidates)
{
    const QSet<QString> asked = contentStems(request);
    const QStringList askedSettings = settingsOf(request);
    QList<Judgement> result;
    for (const SearchCandidate &candidate : candidates) {
        Judgement judgement;
        const QSet<QString> has = contentStems(candidate.content + QLatin1Char(' ') + candidate.ref.relativePath);
        int covered = 0;
        for (const QString &stem : asked) {
            covered += has.contains(stem) ? 1 : 0;
        }
        judgement.coverage = asked.isEmpty() ? 0 : static_cast<double>(covered) / static_cast<double>(asked.size());
        judgement.settings = settingsOf(candidate.content);
        if (!askedSettings.isEmpty() && !judgement.settings.isEmpty()) {
            bool shared = false;
            for (const QString &mine : std::as_const(judgement.settings)) {
                for (const QString &theirs : askedSettings) {
                    shared = shared || sameSetting(mine, theirs);
                }
            }
            // Tied to a setting, none of them the asked one, and the asked
            // one isn't mentioned anywhere in it.
            bool mentionsAsked = false;
            for (const QString &theirs : askedSettings) {
                mentionsAsked = mentionsAsked || !QSet<QString>(contentStems(theirs)).intersect(has).isEmpty();
            }
            judgement.otherSetting = !shared && !mentionsAsked;
        }
        // Coverage carries the score; a shared phrase of the request adds a little.
        double phrase = 0;
        const QSet<QString> requestTrigrams = trigrams(request);
        if (!requestTrigrams.isEmpty() && !QSet<QString>(requestTrigrams).intersect(trigrams(candidate.content)).isEmpty()) {
            phrase = 0.1;
        }
        judgement.score = std::clamp(0.9 * judgement.coverage + phrase, 0.0, 1.0);
        if (judgement.otherSetting) {
            judgement.score *= 0.5;
        }
        result.append(judgement);
    }
    return result;
}

bool foundByMeaning(const SearchCandidate &candidate)
{
    const QString producer = candidate.ref.producer;
    return producer.contains(QStringLiteral("semantic")) || producer.contains(QStringLiteral("hybrid")) || producer.contains(QStringLiteral("linked"))
        || producer.contains(QStringLiteral("alias"))
        || producer.contains(QStringLiteral("compaction")) || producer.contains(QStringLiteral("standing")) || candidate.reason.contains(QStringLiteral("meaning"));
}

Outcome apply(const QStringList &queries, const QList<SearchCandidate> &candidates, const QList<double> &modelScores, const Policy &policy)
{
    Outcome outcome;
    const QString request = queries.value(0);
    // The best judgement over the request and the planner's queries; the
    // setting check always uses the request itself.
    QList<Judgement> judgements = deterministic(request, candidates);
    for (qsizetype q = 1; q < queries.size(); ++q) {
        const QList<Judgement> other = deterministic(queries.at(q), candidates);
        for (qsizetype i = 0; i < judgements.size(); ++i) {
            if (other.at(i).score > judgements.at(i).score) {
                judgements[i].score = other.at(i).score * (judgements.at(i).otherSetting ? 0.5 : 1.0);
                judgements[i].coverage = other.at(i).coverage;
            }
        }
    }
    const bool useModel = modelScores.size() == candidates.size();
    QList<double> scores;
    double best = 0;
    for (qsizetype i = 0; i < candidates.size(); ++i) {
        double score = useModel ? modelScores.at(i) : judgements.at(i).score;
        if (useModel && judgements.at(i).otherSetting) {
            score *= 0.5;
        }
        scores.append(score);
        if (isReranked(candidates.at(i).kind) && (candidates.at(i).kind != Kind::Memory || candidates.at(i).ref.sourceType == QStringLiteral("memory"))) {
            best = std::max(best, score);
        }
    }
    const double floor = std::max(policy.absoluteFloor, policy.relativeFloor * best);

    // Order the reranked ones best first, so duplicates keep the better copy.
    QList<qsizetype> order;
    for (qsizetype i = 0; i < candidates.size(); ++i) {
        order.append(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](qsizetype a, qsizetype b) { return scores.at(a) > scores.at(b); });

    QList<QSet<QString>> keptTrigrams;
    QList<qsizetype> keptIndexes;
    for (const qsizetype i : std::as_const(order)) {
        SearchCandidate candidate = candidates.at(i);
        const Judgement &judgement = judgements.at(i);
        const bool reranked = isReranked(candidate.kind) && (candidate.kind != Kind::Memory || candidate.ref.sourceType == QStringLiteral("memory"));
        QVariantMap trace{
            {QStringLiteral("ref"), candidate.ref.key()},
            {QStringLiteral("kind"), kindName(candidate.kind)},
            {QStringLiteral("retrieverScore"), candidate.score},
            {QStringLiteral("score"), scores.at(i)},
            {QStringLiteral("coverage"), judgement.coverage},
        };
        if (!judgement.settings.isEmpty()) {
            trace.insert(QStringLiteral("settings"), judgement.settings);
        }
        if (!reranked) {
            outcome.kept.append(candidate);
            continue;
        }
        QString reason;
        if (scores.at(i) < floor && !foundByMeaning(candidate)) {
            reason = Omission::lowRelevance;
        } else {
            const QSet<QString> mine = trigrams(candidate.content);
            for (qsizetype k = 0; k < keptTrigrams.size(); ++k) {
                if (overlap(mine, keptTrigrams.at(k)) >= policy.nearDuplicate) {
                    reason = Omission::nearDuplicate;
                    trace.insert(QStringLiteral("duplicateOf"), candidates.at(keptIndexes.at(k)).ref.key());
                    break;
                }
            }
            if (reason.isEmpty()) {
                keptTrigrams.append(mine);
                keptIndexes.append(i);
            }
        }
        trace.insert(QStringLiteral("status"), reason.isEmpty() ? QStringLiteral("kept") : reason);
        outcome.trace.append(trace);
        candidate.score = scores.at(i);
        if (reason.isEmpty()) {
            outcome.kept.append(candidate);
        } else {
            outcome.dropped.append({candidate, reason});
        }
    }

    // A statement tied to another setting yields to one about the same
    // subject that names no setting.
    if (policy.preferNeutralSetting) {
        const QList<SearchCandidate> kept = outcome.kept;
        QList<SearchCandidate> final;
        const QList<Judgement> keptJudgements = deterministic(request, kept);
        for (qsizetype i = 0; i < kept.size(); ++i) {
            const SearchCandidate &candidate = kept.at(i);
            if (!isReranked(candidate.kind) || !keptJudgements.at(i).otherSetting) {
                final.append(candidate);
                continue;
            }
            const QSet<QString> subject = contentStems(candidate.content);
            bool yielded = false;
            for (qsizetype j = 0; j < kept.size() && !yielded; ++j) {
                if (j == i || !isReranked(kept.at(j).kind) || keptJudgements.at(j).otherSetting || !keptJudgements.at(j).settings.isEmpty()) {
                    continue;
                }
                // Same subject: it covers the request at least as well, and
                // the two share most of what the request asks about.
                const QSet<QString> other = contentStems(kept.at(j).content + QLatin1Char(' ') + kept.at(j).ref.relativePath);
                QSet<QString> askedShared = contentStems(request);
                askedShared.intersect(subject);
                askedShared.intersect(other);
                yielded = keptJudgements.at(j).coverage >= keptJudgements.at(i).coverage - 0.25 && askedShared.size() >= 2;
            }
            if (yielded) {
                outcome.dropped.append({candidate, Omission::otherContext});
                for (QVariant &entry : outcome.trace) {
                    QVariantMap map = entry.toMap();
                    if (map.value(QStringLiteral("ref")).toString() == candidate.ref.key()) {
                        map.insert(QStringLiteral("status"), Omission::otherContext);
                        entry = map;
                    }
                }
            } else {
                final.append(candidate);
            }
        }
        outcome.kept = final;
    }
    return outcome;
}

QJsonObject crossEncoderRequest(const QString &model, const QString &request, const QList<SearchCandidate> &candidates)
{
    QJsonArray documents;
    for (const SearchCandidate &candidate : candidates) {
        documents.append(candidate.content.left(2000));
    }
    return {
        {QStringLiteral("model"), model},
        {QStringLiteral("query"), request.left(1000)},
        {QStringLiteral("documents"), documents},
        {QStringLiteral("top_n"), static_cast<int>(candidates.size())},
    };
}

QList<double> parseCrossEncoder(const QByteArray &body, int count, QString *error)
{
    const QJsonArray results = QJsonDocument::fromJson(body).object().value(QStringLiteral("results")).toArray();
    QList<double> raw(count, std::nan(""));
    for (const QJsonValue &value : results) {
        const int index = value.toObject().value(QStringLiteral("index")).toInt(-1);
        if (index >= 0 && index < count) {
            raw[index] = value.toObject().value(QStringLiteral("relevance_score")).toDouble(std::nan(""));
        }
    }
    QList<double> scores;
    for (const double score : std::as_const(raw)) {
        if (std::isnan(score)) {
            if (error) {
                *error = QStringLiteral("the reranker didn't score every candidate");
            }
            return {};
        }
        // Logits or probabilities: squash either to 0..1.
        scores.append(score >= 0.0 && score <= 1.0 ? score : 1.0 / (1.0 + std::exp(-score)));
    }
    return scores;
}
}
