#include "memory_retrieval.h"
#include "memory_admission.h"

#include <QtEndian>

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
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
        QStringLiteral("the"),   QStringLiteral("and"),   QStringLiteral("for"),   QStringLiteral("are"),   QStringLiteral("but"),
        QStringLiteral("not"),   QStringLiteral("you"),   QStringLiteral("your"),  QStringLiteral("all"),   QStringLiteral("any"),
        QStringLiteral("can"),   QStringLiteral("had"),   QStringLiteral("her"),   QStringLiteral("was"),   QStringLiteral("one"),
        QStringLiteral("our"),   QStringLiteral("out"),   QStringLiteral("has"),   QStringLiteral("him"),   QStringLiteral("his"),
        QStringLiteral("how"),   QStringLiteral("its"),   QStringLiteral("may"),   QStringLiteral("now"),   QStringLiteral("who"),
        QStringLiteral("did"),   QStringLiteral("get"),   QStringLiteral("let"),   QStringLiteral("say"),   QStringLiteral("she"),
        QStringLiteral("too"),   QStringLiteral("use"),   QStringLiteral("what"),  QStringLiteral("which"), QStringLiteral("when"),
        QStringLiteral("where"), QStringLiteral("why"),   QStringLiteral("with"),  QStringLiteral("this"),  QStringLiteral("that"),
        QStringLiteral("these"), QStringLiteral("those"), QStringLiteral("from"),  QStringLiteral("have"),  QStringLiteral("been"),
        QStringLiteral("were"),  QStringLiteral("will"),  QStringLiteral("would"), QStringLiteral("should"), QStringLiteral("could"),
        QStringLiteral("does"),  QStringLiteral("about"), QStringLiteral("into"),  QStringLiteral("than"),  QStringLiteral("then"),
        QStringLiteral("them"),  QStringLiteral("they"),  QStringLiteral("their"), QStringLiteral("there"), QStringLiteral("here"),
        QStringLiteral("some"),  QStringLiteral("such"),  QStringLiteral("only"),  QStringLiteral("also"),  QStringLiteral("just"),
        QStringLiteral("again"), QStringLiteral("tell"),  QStringLiteral("know"),  QStringLiteral("remind"), QStringLiteral("please"),
        QStringLiteral("called"), QStringLiteral("named"), QStringLiteral("currently"), QStringLiteral("right"), QStringLiteral("still"),
        QStringLiteral("remember"), QStringLiteral("recall"), QStringLiteral("anything"), QStringLiteral("something"),
    };
    return words;
}

QString ftsQuery(const QStringList &terms)
{
    QStringList escaped;
    for (QString term : terms) {
        escaped.append(QLatin1Char('"') + term.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"'));
    }
    return escaped.join(QStringLiteral(" OR "));
}

// Light stemming so "decided" meets "decision"-free text about "decide":
// only plural and past-tense endings, nothing that changes meaning.
QString stem(const QString &term)
{
    if (term.size() > 5 && term.endsWith(QStringLiteral("ies"))) {
        return term.left(term.size() - 3) + QLatin1Char('y');
    }
    if (term.size() > 4 && term.endsWith(QLatin1Char('s')) && !term.endsWith(QStringLiteral("ss"))) {
        return term.left(term.size() - 1);
    }
    if (term.size() > 5 && term.endsWith(QStringLiteral("ed"))) {
        return term.left(term.size() - 2);
    }
    return term;
}

double daysSince(const QString &iso)
{
    const QDateTime when = QDateTime::fromString(iso, Qt::ISODateWithMs);
    if (!when.isValid()) {
        return 0;
    }
    return std::max<double>(0, when.secsTo(QDateTime::currentDateTimeUtc()) / 86400.0);
}

// Dot product of a unit query with a stored Float32 little-endian vector
// (the embedding index's storage format).
double dot(const QVector<float> &query, const QByteArray &blob)
{
    if (blob.size() != query.size() * 4) {
        return 0;
    }
    const auto *bytes = reinterpret_cast<const uchar *>(blob.constData());
    double sum = 0;
    for (qsizetype index = 0; index < query.size(); ++index) {
        sum += double(query.at(index)) * double(qFromLittleEndian<float>(bytes + index * 4));
    }
    return sum;
}

double originWeight(const QString &origin, double inferredWeight)
{
    if (origin == Memory::Origin::person || origin == Memory::Origin::observed) {
        return 1.0;
    }
    return inferredWeight;
}
}

namespace Memory
{
QStringList queryTerms(const QString &text)
{
    static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{N}][\\p{L}\\p{N}_.\\-]*[\\p{L}\\p{N}]|[\\p{L}\\p{N}]"));
    QStringList terms;
    QSet<QString> seen;
    auto matches = word.globalMatch(text);
    while (matches.hasNext()) {
        QString term = matches.next().captured(0).toLower();
        while (term.endsWith(QLatin1Char('.'))) {
            term.chop(1);
        }
        const bool identifier = term.contains(QRegularExpression(QStringLiteral("[0-9_\\-]")));
        if ((term.size() < 3 && !identifier) || stopWords().contains(term) || seen.contains(term)) {
            continue;
        }
        seen.insert(term);
        terms.append(term);
    }
    return terms.mid(0, 24);
}

bool asksAboutThePast(const QString &text)
{
    static const QRegularExpression cue(
        QStringLiteral("\\b(?:used\\s+to|previous(?:ly)?|before(?:\\s+(?:that|it|the))?|originally|formerly|earlier|at\\s+first|initially|"
                       "history|histor(?:y|ical)|old(?:er)?\\s+(?:name|value|one|version)|what\\s+was|what\\s+were|who\\s+was|where\\s+was|"
                       "how\\s+has|changed|change[sd]?\\s+(?:from|over)|over\\s+time|timeline|first\\s+(?:called|named))\\b"),
        QRegularExpression::CaseInsensitiveOption
    );
    return cue.match(text).hasMatch();
}

namespace
{
// Lower case, punctuation as spaces, single-spaced, padded: "the ripple
// queue" is found in " the ingest service depends on the ripple queue ".
QString plainWords(const QString &text)
{
    static const QRegularExpression separators(QStringLiteral("[^\\p{L}\\p{N}]+"));
    static const QRegularExpression possessive(QStringLiteral("['’]s\\b"));
    QString lowered = text.toLower();
    lowered.remove(possessive);
    return QLatin1Char(' ') + lowered.split(separators, Qt::SkipEmptyParts).join(QLatin1Char(' ')) + QLatin1Char(' ');
}

void followRenames(CoreDatabase &database, const Reader &reader, SearchResult &result)
{
    QSet<QString> present;
    QString text;
    for (const Hit &hit : std::as_const(result.hits)) {
        present.insert(hit.memory.value(QStringLiteral("id")).toString());
        if (!hit.historical) {
            text += plainWords(hit.memory.value(QStringLiteral("content")).toString());
        }
    }
    auto statement = database.prepare(QStringLiteral(
        "SELECT m.id, m.kind, m.scope, m.agent_id, m.hat_id, m.library_id, m.chat_id, m.subject, m.property, m.content, m.statement_type, m.sensitivity, "
        "m.expires_at, m.origin, m.status, m.review_status, m.importance, m.confidence, m.valid_from, m.valid_until, m.created_at, m.sources_json "
        "FROM memories m WHERE m.property = 'name' AND m.subject <> '' AND m.status = 'active' AND %1 ORDER BY m.valid_from DESC, m.id LIMIT 500"
    ).arg(readableSql()));
    bindReader(statement, reader);
    int added = 0;
    const double floor = result.hits.constLast().score;
    for (const QVariantMap &row : statement.all()) {
        const QString id = row.value(QStringLiteral("id")).toString();
        const QString subject = row.value(QStringLiteral("subject")).toString();
        // A one-word subject ("ship") is too common to follow by itself.
        if (present.contains(id) || !subject.contains(QLatin1Char(' ')) || !text.contains(plainWords(subject))) {
            continue;
        }
        Hit hit;
        hit.memory = QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("kind"), row.value(QStringLiteral("kind"))},
            {QStringLiteral("scope"), row.value(QStringLiteral("scope"))},
            {QStringLiteral("agentId"), row.value(QStringLiteral("agent_id"))},
            {QStringLiteral("hatId"), row.value(QStringLiteral("hat_id"))},
            {QStringLiteral("libraryId"), row.value(QStringLiteral("library_id"))},
            {QStringLiteral("chatId"), row.value(QStringLiteral("chat_id"))},
            {QStringLiteral("subject"), subject},
            {QStringLiteral("property"), row.value(QStringLiteral("property"))},
            {QStringLiteral("statementType"), row.value(QStringLiteral("statement_type"))},
            {QStringLiteral("sensitivity"), row.value(QStringLiteral("sensitivity"))},
            {QStringLiteral("expiresAt"), row.value(QStringLiteral("expires_at"))},
            {QStringLiteral("content"), row.value(QStringLiteral("content"))},
            {QStringLiteral("origin"), row.value(QStringLiteral("origin"))},
            {QStringLiteral("status"), row.value(QStringLiteral("status"))},
            {QStringLiteral("reviewStatus"), row.value(QStringLiteral("review_status"))},
            {QStringLiteral("importance"), row.value(QStringLiteral("importance")).toDouble()},
            {QStringLiteral("confidence"), row.value(QStringLiteral("confidence")).toDouble()},
            {QStringLiteral("validFrom"), row.value(QStringLiteral("valid_from"))},
            {QStringLiteral("validUntil"), row.value(QStringLiteral("valid_until"))},
            {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
            {QStringLiteral("sources"), QJsonDocument::fromJson(row.value(QStringLiteral("sources_json")).toString().toUtf8()).array().toVariantList()},
        };
        if (!readable(hit.memory, reader)) {
            continue;
        }
        hit.score = std::round(floor * 0.99 * 1e6) / 1e6;
        hit.reason = QStringLiteral("renames %1, which a result names").arg(subject);
        result.hits.append(hit);
        present.insert(id);
        if (++added == 3) {
            break;
        }
    }
    result.diagnostics.insert(QStringLiteral("renamesFollowed"), added);
}
} // namespace

namespace
{
// For each current fact, a newer explicit change that may have overtaken it
// from another slot (see Hit::mayHaveChangedBy). Only what this reader may
// read, and for a model off this computer only what may leave it.
void noteLaterChanges(CoreDatabase &database, const Reader &reader, SearchResult &result)
{
    for (Hit &hit : result.hits) {
        const QVariantMap &memory = hit.memory;
        const QString subject = memory.value(QStringLiteral("subject")).toString();
        const QString property = memory.value(QStringLiteral("property")).toString();
        if (hit.historical || subject.isEmpty() || memory.value(QStringLiteral("kind")).toString() == Kind::episodic) {
            continue;
        }
        // 1. the same subject, an unlabelled value, then a stated change;
        // 2. "Dana Reyes is the art lead", then Dana Reyes changed;
        // 3. "Juno reports to Pell", then "Pell now reports to Juno".
        // One query for the case that applies, each on an index (the slot,
        // or the owner's scope); other properties are placed by their slot
        // and need no lookup.
        QString which;
        // Without statistics SQLite prefers the owner's scope index, which
        // walks every memory of the owner; the slot index finds the subject.
        QString index;
        if (property.isEmpty()) {
            index = QStringLiteral(" INDEXED BY memories_slot_index");
            which = QStringLiteral("m.subject = :subject AND m.property = 'state'");
        } else if (property == QStringLiteral("identity")) {
            which = QStringLiteral("m.property IN ('state', 'identity') AND m.subject <> :subject AND length(m.subject) > 3 "
                                   "AND instr(lower(:content), m.subject) > 0 AND instr(lower(m.content), :subject) = 0");
        } else if (property == QStringLiteral("manager")) {
            which = QStringLiteral("m.property = 'manager' AND m.subject <> :subject AND instr(lower(:content), m.subject) > 0 "
                                   "AND instr(lower(m.content), :subject) > 0");
        } else {
            continue;
        }
        const auto orNull = [](const QString &value) { return value.isEmpty() ? QVariant() : QVariant(value); };
        auto lookup = database.prepare(QStringLiteral(
            "SELECT m.content, m.valid_from, m.sensitivity FROM memories m%1 WHERE m.status = 'active' AND m.kind <> 'episodic' AND m.id <> :self "
            "AND m.valid_from > :from AND m.scope = :scope AND m.agent_id IS :owner_agent AND m.hat_id IS :owner_hat "
            "AND m.library_id IS :owner_library AND %2 AND %3 ORDER BY m.valid_from DESC LIMIT 1").arg(index, which, readableSql()));
        lookup.bind(QStringLiteral(":self"), memory.value(QStringLiteral("id")));
        lookup.bind(QStringLiteral(":from"), memory.value(QStringLiteral("validFrom")));
        lookup.bind(QStringLiteral(":scope"), memory.value(QStringLiteral("scope")));
        lookup.bind(QStringLiteral(":owner_agent"), orNull(memory.value(QStringLiteral("agentId")).toString()));
        lookup.bind(QStringLiteral(":owner_hat"), orNull(memory.value(QStringLiteral("hatId")).toString()));
        lookup.bind(QStringLiteral(":owner_library"), orNull(memory.value(QStringLiteral("libraryId")).toString()));
        lookup.bind(QStringLiteral(":subject"), subject);
        if (!property.isEmpty()) {
            lookup.bind(QStringLiteral(":content"), memory.value(QStringLiteral("content")));
        }
        bindReader(lookup, reader);
        const auto row = lookup.one();
        if (row && (!reader.external || Admission::mayLeaveDevice(row->value(QStringLiteral("content")).toString(), row->value(QStringLiteral("sensitivity")).toString()))) {
            hit.mayHaveChangedBy = row->value(QStringLiteral("content")).toString();
            hit.mayHaveChangedAt = row->value(QStringLiteral("valid_from")).toString();
        }
    }
}
}

SearchResult search(CoreDatabase &database, const QString &query, const Reader &reader, const SearchPolicy &policy, const QVector<float> &queryVector)
{
    QElapsedTimer timer;
    timer.start();
    SearchResult result;
    const QStringList terms = queryTerms(query);
    const bool pastAsked = policy.history == QStringLiteral("always") || (policy.history == QStringLiteral("auto") && asksAboutThePast(query));
    result.diagnostics.insert(QStringLiteral("terms"), terms);
    result.diagnostics.insert(QStringLiteral("historyIncluded"), pastAsked);

    if (terms.isEmpty() && queryVector.isEmpty()) {
        result.diagnostics.insert(QStringLiteral("ms"), timer.elapsed());
        return result;
    }

    QStringList stemmed;
    for (const QString &term : terms) {
        stemmed.append(stem(term));
    }
    // Match stems too, so "trains" finds "train".
    QStringList ftsTerms = terms;
    for (const QString &term : stemmed) {
        if (!ftsTerms.contains(term)) {
            ftsTerms.append(term);
        }
    }

    QString kindFilter;
    if (policy.kinds.isEmpty() && !asksAboutEpisodes(query)) {
        // A conversation's summary repeats the facts formed from it; it
        // earns its place only when the request is about what happened.
        kindFilter = QStringLiteral(" AND m.kind <> 'episodic'");
    } else if (!policy.kinds.isEmpty()) {
        QStringList quoted;
        for (const QString &kind : policy.kinds) {
            if (kinds().contains(kind)) {
                quoted.append(QLatin1Char('\'') + kind + QLatin1Char('\''));
            }
        }
        if (!quoted.isEmpty()) {
            kindFilter = QStringLiteral(" AND m.kind IN (%1)").arg(quoted.join(QLatin1Char(',')));
        }
    }
    const QString statusFilter = pastAsked ? QStringLiteral(" AND m.status IN ('active', 'superseded')") : QStringLiteral(" AND m.status = 'active'");

    struct Candidate
    {
        QVariantMap row;
        double lexical = 0;
        double semantic = 0;
    };
    QHash<QString, Candidate> candidates;

    if (!terms.isEmpty()) {
        // Prefix matches catch inflections the stemmer misses ("decid*").
        auto statement = database.prepare(QStringLiteral(
            "SELECT m.id, m.kind, m.scope, m.agent_id, m.hat_id, m.library_id, m.chat_id, m.subject, m.property, m.content, m.statement_type, "
            "m.sensitivity, m.expires_at, m.origin, m.status, "
            "m.review_status, m.importance, m.confidence, m.valid_from, m.valid_until, m.superseded_by, m.sources_json, m.created_at, "
            "bm25(memory_search, 2.0, 1.0) AS rank "
            "FROM memory_search JOIN memory_search_rows r ON r.search_rowid = memory_search.rowid JOIN memories m ON m.id = r.memory_id "
            "WHERE memory_search MATCH :query AND %1%2%3 ORDER BY rank LIMIT 200"
        ).arg(readableSql(), statusFilter, kindFilter));
        statement.bind(QStringLiteral(":query"), ftsQuery(ftsTerms));
        bindReader(statement, reader);
        for (const QVariantMap &row : statement.all()) {
            Candidate candidate;
            candidate.row = row;
            const double rank = std::max(0.0, -row.value(QStringLiteral("rank")).toDouble());
            candidate.lexical = rank / (rank + 1.0);
            candidates.insert(row.value(QStringLiteral("id")).toString(), candidate);
        }
    }

    if (!queryVector.isEmpty() && !policy.embeddingModel.isEmpty()) {
        // Memories are few per reader, so an exact scan over the readable
        // ones is enough; the embedding index owns the vectors. CROSS JOIN
        // keeps SQLite's order: the reader's memories first (the scope
        // index), then their vectors. Left to choose, it walked every
        // memory vector instead (7x slower at 100,000; LAB.md, "Performance").
        auto statement = database.prepare(QStringLiteral(
            "SELECT m.id, m.kind, m.scope, m.agent_id, m.hat_id, m.library_id, m.chat_id, m.subject, m.property, m.content, m.statement_type, "
            "m.sensitivity, m.expires_at, m.origin, m.status, "
            "m.review_status, m.importance, m.confidence, m.valid_from, m.valid_until, m.superseded_by, m.sources_json, m.created_at, v.vector "
            "FROM memories m CROSS JOIN embedding_sources s ON s.source_type = 'memory' AND s.source_id = m.id "
            "CROSS JOIN embedding_vectors v ON v.content_hash = s.content_hash AND v.model = :model AND v.dimensions = :dimensions AND v.input_version = :version "
            "WHERE %1%2%3"
        ).arg(readableSql(), statusFilter, kindFilter));
        bindReader(statement, reader);
        statement.bind(QStringLiteral(":model"), policy.embeddingModel);
        statement.bind(QStringLiteral(":dimensions"), policy.embeddingDimensions);
        statement.bind(QStringLiteral(":version"), policy.embeddingInputVersion);
        // Streamed, keeping only the best matches: the vectors are never
        // all held at once, and no row limit cuts the scan short.
        QList<QPair<double, QVariantMap>> best;
        const int keep = std::max(policy.limit * 4, 48);
        int scanned = 0;
        while (statement.step()) {
            ++scanned;
            const double similarity = dot(queryVector, statement.value(statement.columnCount() - 1).toByteArray());
            if (best.size() >= keep && similarity <= best.constLast().first) {
                continue;
            }
            QVariantMap row = statement.row();
            row.remove(QStringLiteral("vector"));
            const auto at = std::lower_bound(best.begin(), best.end(), similarity, [](const auto &item, double value) { return item.first > value; });
            best.insert(at, {similarity, row});
            if (best.size() > keep) {
                best.removeLast();
            }
        }
        result.diagnostics.insert(QStringLiteral("vectorsScanned"), scanned);
        for (const auto &[similarity, row] : std::as_const(best)) {
            const QString id = row.value(QStringLiteral("id")).toString();
            Candidate &candidate = candidates[id];
            if (candidate.row.isEmpty()) {
                candidate.row = row;
            }
            candidate.semantic = std::max(0.0, similarity);
        }
    }
    result.diagnostics.insert(QStringLiteral("candidates"), candidates.size());

    // What replaced each superseded memory, for its label.
    QHash<QString, QPair<QString, QString>> replacements;
    if (pastAsked) {
        for (const Candidate &candidate : std::as_const(candidates)) {
            const QString by = candidate.row.value(QStringLiteral("superseded_by")).toString();
            if (!by.isEmpty() && !replacements.contains(by)) {
                // Only what this reader may read: a replacement that was set
                // aside, rejected or is out of scope is never quoted.
                auto lookup = database.prepare(QStringLiteral("SELECT m.content, m.valid_from, m.sensitivity FROM memories m WHERE m.id = :id AND %1").arg(readableSql()));
                lookup.bind(QStringLiteral(":id"), by);
                bindReader(lookup, reader);
                const auto row = lookup.one();
                // A replacement that may not leave the device isn't quoted to
                // a model that is off it (the SQL checks the stored mark,
                // this the text as the rules read it today).
                if (row && (!reader.external || Admission::mayLeaveDevice(row->value(QStringLiteral("content")).toString(), row->value(QStringLiteral("sensitivity")).toString()))) {
                    replacements.insert(by, {row->value(QStringLiteral("content")).toString(), row->value(QStringLiteral("valid_from")).toString()});
                }
            }
        }
    }

    for (const Candidate &candidate : std::as_const(candidates)) {
        const QVariantMap &row = candidate.row;
        const QString haystack = (row.value(QStringLiteral("subject")).toString() + QLatin1Char(' ') + row.value(QStringLiteral("content")).toString()).toLower();
        const QString subject = row.value(QStringLiteral("subject")).toString();
        int covered = 0;
        for (qsizetype index = 0; index < terms.size(); ++index) {
            if (haystack.contains(terms.at(index)) || haystack.contains(stemmed.at(index))) {
                ++covered;
            }
        }
        const double coverage = terms.isEmpty() ? 0 : double(covered) / terms.size();
        // A request that names a memory's whole subject is about it.
        bool subjectNamed = !subject.isEmpty();
        for (const QString &word : subject.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
            if (!terms.contains(word) && !stemmed.contains(stem(word))) {
                subjectNamed = false;
                break;
            }
        }
        const bool semanticallyClose = candidate.semantic >= 0.55;
        if (coverage < policy.minimumCoverage && !subjectNamed && !semanticallyClose) {
            continue;
        }
        const double age = daysSince(row.value(QStringLiteral("valid_from")).toString());
        const double recency = 1.0 / (1.0 + age / 180.0);
        const double weight = originWeight(row.value(QStringLiteral("origin")).toString(), policy.inferredWeight);
        const double relevance = queryVector.isEmpty()
            ? 0.65 * coverage + 0.35 * candidate.lexical
            : (1.0 - policy.semanticWeight) * (0.65 * coverage + 0.35 * candidate.lexical) + policy.semanticWeight * candidate.semantic;
        double score = relevance * weight + (subjectNamed ? 0.25 : 0) + 0.06 * row.value(QStringLiteral("importance")).toDouble()
            + 0.04 * row.value(QStringLiteral("confidence")).toDouble() + 0.03 * recency;

        Hit hit;
        hit.memory = QVariantMap{
            {QStringLiteral("id"), row.value(QStringLiteral("id"))},
            {QStringLiteral("kind"), row.value(QStringLiteral("kind"))},
            {QStringLiteral("scope"), row.value(QStringLiteral("scope"))},
            {QStringLiteral("agentId"), row.value(QStringLiteral("agent_id"))},
            {QStringLiteral("hatId"), row.value(QStringLiteral("hat_id"))},
            {QStringLiteral("libraryId"), row.value(QStringLiteral("library_id"))},
            {QStringLiteral("chatId"), row.value(QStringLiteral("chat_id"))},
            {QStringLiteral("subject"), subject},
            {QStringLiteral("property"), row.value(QStringLiteral("property"))},
            {QStringLiteral("statementType"), row.value(QStringLiteral("statement_type"))},
            {QStringLiteral("sensitivity"), row.value(QStringLiteral("sensitivity"))},
            {QStringLiteral("expiresAt"), row.value(QStringLiteral("expires_at"))},
            {QStringLiteral("content"), row.value(QStringLiteral("content"))},
            {QStringLiteral("origin"), row.value(QStringLiteral("origin"))},
            {QStringLiteral("status"), row.value(QStringLiteral("status"))},
            {QStringLiteral("reviewStatus"), row.value(QStringLiteral("review_status"))},
            {QStringLiteral("importance"), row.value(QStringLiteral("importance")).toDouble()},
            {QStringLiteral("confidence"), row.value(QStringLiteral("confidence")).toDouble()},
            {QStringLiteral("validFrom"), row.value(QStringLiteral("valid_from"))},
            {QStringLiteral("validUntil"), row.value(QStringLiteral("valid_until"))},
            {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
            {QStringLiteral("sources"), QJsonDocument::fromJson(row.value(QStringLiteral("sources_json")).toString().toUtf8()).array().toVariantList()},
        };
        // Belt and braces: the SQL already applied the rule.
        if (!readable(hit.memory, reader)) {
            continue;
        }
        if (row.value(QStringLiteral("status")).toString() == QStringLiteral("superseded")) {
            hit.historical = true;
            const auto replacement = replacements.value(row.value(QStringLiteral("superseded_by")).toString());
            hit.replacedBy = replacement.first;
            hit.replacedAt = row.value(QStringLiteral("valid_until")).toString();
            score *= 0.9;
        }
        hit.score = std::round(score * 1e6) / 1e6;
        QStringList why;
        why.append(QStringLiteral("covers %1 of %2 terms").arg(covered).arg(terms.size()));
        if (subjectNamed) {
            why.append(QStringLiteral("names its subject"));
        }
        if (candidate.semantic > 0) {
            why.append(QStringLiteral("similarity %1").arg(candidate.semantic, 0, 'f', 2));
        }
        if (hit.historical) {
            why.append(QStringLiteral("superseded; the request asks about the past"));
        }
        hit.reason = why.join(QStringLiteral(", "));
        result.hits.append(hit);
    }

    // Best first; ties by validity time, then id, so the order never
    // depends on the database's row order.
    std::sort(result.hits.begin(), result.hits.end(), [](const Hit &left, const Hit &right) {
        if (left.score != right.score) {
            return left.score > right.score;
        }
        const QString leftFrom = left.memory.value(QStringLiteral("validFrom")).toString();
        const QString rightFrom = right.memory.value(QStringLiteral("validFrom")).toString();
        if (leftFrom != rightFrom) {
            return leftFrom > rightFrom;
        }
        return left.memory.value(QStringLiteral("id")).toString() < right.memory.value(QStringLiteral("id")).toString();
    });
    result.diagnostics.insert(QStringLiteral("considered"), result.hits.size());
    if (result.hits.size() > policy.limit) {
        result.hits = result.hits.mid(0, policy.limit);
    }
    if (policy.followRenames && !result.hits.isEmpty()) {
        followRenames(database, reader, result);
    }
    noteLaterChanges(database, reader, result);
    result.diagnostics.insert(QStringLiteral("ms"), timer.elapsed());
    return result;
}

namespace
{
// One stored row (the columns formedFrom and standingPreferences select) as a Hit.
Hit hitFromRow(const QVariantMap &row)
{
    Hit hit;
    hit.memory = QVariantMap{
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("kind"), row.value(QStringLiteral("kind"))},
        {QStringLiteral("scope"), row.value(QStringLiteral("scope"))},
        {QStringLiteral("agentId"), row.value(QStringLiteral("agent_id"))},
        {QStringLiteral("hatId"), row.value(QStringLiteral("hat_id"))},
        {QStringLiteral("libraryId"), row.value(QStringLiteral("library_id"))},
        {QStringLiteral("chatId"), row.value(QStringLiteral("chat_id"))},
        {QStringLiteral("subject"), row.value(QStringLiteral("subject"))},
        {QStringLiteral("property"), row.value(QStringLiteral("property"))},
        {QStringLiteral("statementType"), row.value(QStringLiteral("statement_type"))},
        {QStringLiteral("sensitivity"), row.value(QStringLiteral("sensitivity"))},
        {QStringLiteral("expiresAt"), row.value(QStringLiteral("expires_at"))},
        {QStringLiteral("content"), row.value(QStringLiteral("content"))},
        {QStringLiteral("origin"), row.value(QStringLiteral("origin"))},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("reviewStatus"), row.value(QStringLiteral("review_status"))},
        {QStringLiteral("importance"), row.value(QStringLiteral("importance")).toDouble()},
        {QStringLiteral("confidence"), row.value(QStringLiteral("confidence")).toDouble()},
        {QStringLiteral("validFrom"), row.value(QStringLiteral("valid_from"))},
        {QStringLiteral("validUntil"), row.value(QStringLiteral("valid_until"))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("sources"), QJsonDocument::fromJson(row.value(QStringLiteral("sources_json")).toString().toUtf8()).array().toVariantList()},
    };
    return hit;
}
}

QList<Hit> formedFrom(CoreDatabase &database, const QStringList &messageIds, const QStringList &excluded, const Reader &reader, int limit)
{
    QList<Hit> hits;
    if (messageIds.isEmpty()) {
        return hits;
    }
    const auto json = [](const QStringList &values) {
        return QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(values)).toJson(QJsonDocument::Compact));
    };
    auto statement = database.prepare(QStringLiteral(
        "SELECT DISTINCT m.id, m.kind, m.scope, m.agent_id, m.hat_id, m.library_id, m.chat_id, m.subject, m.property, m.content, m.statement_type, "
        "m.sensitivity, m.expires_at, m.origin, m.status, "
        "m.review_status, m.importance, m.confidence, m.valid_from, m.valid_until, m.sources_json, m.created_at "
        "FROM memories m JOIN memory_sources ms ON ms.memory_id = m.id "
        "WHERE ms.source_type = 'chat-message' AND ms.source_id IN (SELECT value FROM json_each(:omitted)) "
        "AND NOT EXISTS (SELECT 1 FROM memory_sources inc WHERE inc.memory_id = m.id AND inc.source_type = 'chat-message' "
        "AND inc.source_id IN (SELECT value FROM json_each(:included))) "
        "AND m.status = 'active' AND m.kind <> 'episodic' AND %1 "
        "ORDER BY m.importance DESC, m.valid_from DESC, m.id LIMIT :limit"
    ).arg(readableSql()));
    statement.bind(QStringLiteral(":omitted"), json(messageIds));
    statement.bind(QStringLiteral(":included"), json(excluded));
    statement.bind(QStringLiteral(":limit"), std::max(1, limit));
    bindReader(statement, reader);
    for (const QVariantMap &row : statement.all()) {
        Hit hit = hitFromRow(row);
        if (!readable(hit.memory, reader)) {
            continue;
        }
        // Above query matches: these stand in for messages the model would
        // otherwise have read.
        hit.score = 1.0 + 0.1 * hit.memory.value(QStringLiteral("importance")).toDouble();
        hit.reason = QStringLiteral("formed from earlier messages of this conversation that did not fit");
        hits.append(hit);
    }
    return hits;
}

QList<Hit> standingPreferences(CoreDatabase &database, const Reader &reader, int limit)
{
    QList<Hit> hits;
    if (limit <= 0) {
        return hits;
    }
    // What the person asked for themselves, current and readable: an
    // inferred or imported rule never becomes standing.
    auto statement = database.prepare(QStringLiteral(
        "SELECT m.id, m.kind, m.scope, m.agent_id, m.hat_id, m.library_id, m.chat_id, m.subject, m.property, m.content, m.statement_type, "
        "m.sensitivity, m.expires_at, m.origin, m.status, "
        "m.review_status, m.importance, m.confidence, m.valid_from, m.valid_until, m.sources_json, m.created_at "
        "FROM memories m WHERE m.kind = 'procedural' AND m.statement_type = 'preference' AND m.origin = 'person' "
        "AND m.status = 'active' AND %1 ORDER BY m.valid_from DESC, m.id LIMIT :limit"
    ).arg(readableSql()));
    statement.bind(QStringLiteral(":limit"), limit);
    bindReader(statement, reader);
    for (const QVariantMap &row : statement.all()) {
        Hit hit = hitFromRow(row);
        if (!readable(hit.memory, reader)) {
            continue;
        }
        hit.score = 0.5 + 0.1 * hit.memory.value(QStringLiteral("importance")).toDouble();
        hit.reason = QStringLiteral("a standing preference the person gave");
        hits.append(hit);
    }
    return hits;
}

QString render(const Hit &hit)
{
    // What the memory says. Its kind, origin and dates travel as attributes
    // of the <source> block (ContextSources::memories), so the model reads
    // them as provenance, not as part of the fact.
    QString text = hit.memory.value(QStringLiteral("content")).toString();
    if (hit.historical) {
        text += QStringLiteral("\n(No longer current: superseded on %1%2.)")
                    .arg(hit.replacedAt.left(10), hit.replacedBy.isEmpty() ? QString() : QStringLiteral(" by: ") + hit.replacedBy);
    } else if (!hit.mayHaveChangedBy.isEmpty()) {
        text += QStringLiteral("\n(May have changed since %1: %2)").arg(hit.mayHaveChangedAt.left(10), hit.mayHaveChangedBy);
    }
    return text;
}

bool asksAboutEpisodes(const QString &text)
{
    static const QRegularExpression cue(
        QStringLiteral("\\b(?:when\\s+did|last\\s+time|what\\s+did\\s+(?:we|i|you)\\s+(?:discuss|talk|decide|say)|talked\\s+about|discussed|conversation|"
                       "session|recap|yesterday|last\\s+(?:week|month)|ago|earlier\\s+today|catch\\s+me\\s+up|summar(?:y|ize|ise))\\b"),
        QRegularExpression::CaseInsensitiveOption
    );
    return cue.match(text).hasMatch();
}
}
