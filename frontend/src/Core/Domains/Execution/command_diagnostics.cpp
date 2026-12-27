#include "command_diagnostics.h"

#include <QRegularExpression>

namespace CommandDiagnostics
{
namespace
{
const QRegularExpression &gccLike()
{
    // path:line:col: error: message   (also "fatal error", "warning", "note" skipped)
    static const QRegularExpression pattern(QStringLiteral(R"(^(.+?):(\d+):(?:(\d+):)?\s*(fatal error|error|warning):\s*(.*)$)"));
    return pattern;
}

const QRegularExpression &msvc()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^\s*(.+?)\((\d+)(?:,(\d+))?\)\s*:\s*(fatal error|error|warning)\s+(\w+\d+)\s*:\s*(.*)$)"));
    return pattern;
}

const QRegularExpression &cmakeError()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^CMake Error(?: at (.+?):(\d+))?.*?:?\s*(.*)$)"));
    return pattern;
}

const QRegularExpression &qtTotals()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^Totals:\s*(\d+) passed,\s*(\d+) failed,\s*(\d+) skipped)"));
    return pattern;
}

const QRegularExpression &qtFail()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^FAIL!\s*:\s*(\S+?)\(\)\s*(.*)$)"));
    return pattern;
}

const QRegularExpression &qtLocation()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^\s*Loc:\s*\[(.+?)\((\d+)\)\])"));
    return pattern;
}

const QRegularExpression &ctestSummary()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^\d+% tests passed,\s*(\d+) tests? failed out of (\d+))"));
    return pattern;
}

const QRegularExpression &ctestFailure()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^\s*\d+/\d+ Test\s+#\d+:\s*(\S+)\s+\.+\*+\s*(Failed|Exception|Timeout|Not Run).*$)"));
    return pattern;
}

const QRegularExpression &tapCount()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^#\s*(pass|fail|skipped|skip|todo)\s+(\d+)\s*$)"));
    return pattern;
}

const QRegularExpression &tapNotOk()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^\s*not ok \d+ - (.+)$)"));
    return pattern;
}

const QRegularExpression &pytestSummary()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^=+ (.*?(?:passed|failed|error).*?) in [\d.]+s)"));
    return pattern;
}

const QRegularExpression &pytestFailed()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^FAILED (\S+))"));
    return pattern;
}

const QRegularExpression &cargoSummary()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^test result: \w+\. (\d+) passed; (\d+) failed; (\d+) ignored)"));
    return pattern;
}

const QRegularExpression &goFail()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^--- FAIL: (\S+))"));
    return pattern;
}

const QRegularExpression &ninjaFailed()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^FAILED: (.+)$)"));
    return pattern;
}

const QRegularExpression &npmError()
{
    static const QRegularExpression pattern(QStringLiteral(R"(^npm (?:ERR!|error) (.+)$)"));
    return pattern;
}

QString clean(QString line)
{
    // ANSI colour codes, in case a tool ignores NO_COLOR.
    static const QRegularExpression ansi(QStringLiteral("\x1b\\[[0-9;]*[A-Za-z]"));
    line.remove(ansi);
    if (line.endsWith(QLatin1Char('\r'))) {
        line.chop(1);
    }
    return line;
}
}

QVariantMap Problem::toMap() const
{
    QVariantMap map{{QStringLiteral("severity"), severity}, {QStringLiteral("message"), message}, {QStringLiteral("source"), source}};
    if (!file.isEmpty()) {
        map.insert(QStringLiteral("file"), file);
    }
    if (line > 0) {
        map.insert(QStringLiteral("line"), line);
    }
    if (column > 0) {
        map.insert(QStringLiteral("column"), column);
    }
    return map;
}

Collector::Collector(int maxProblems, int tailLines)
    : m_maxProblems(maxProblems)
    , m_tailLines(tailLines)
{
}

void Collector::addProblem(Problem problem)
{
    problem.message = problem.message.left(400);
    if (problem.severity == QStringLiteral("warning")) {
        ++m_warnings;
    } else {
        ++m_errors;
    }
    // Errors first: warnings fill only what errors leave.
    if (m_problems.size() < m_maxProblems) {
        m_problems.append(problem);
        return;
    }
    if (problem.severity != QStringLiteral("warning")) {
        for (qsizetype index = m_problems.size() - 1; index >= 0; --index) {
            if (m_problems.at(index).severity == QStringLiteral("warning")) {
                m_problems.removeAt(index);
                m_problems.append(problem);
                return;
            }
        }
    }
}

void Collector::addLine(const QString &raw)
{
    const QString line = clean(raw);
    ++m_lines;
    m_tail.append(line.left(400));
    while (m_tail.size() > m_tailLines) {
        m_tail.removeFirst();
    }

    QRegularExpressionMatch match = msvc().match(line);
    if (match.hasMatch()) {
        addProblem({match.captured(1).trimmed(), match.captured(2).toInt(), match.captured(3).toInt(),
                    match.captured(4).contains(QStringLiteral("error")) ? QStringLiteral("error") : QStringLiteral("warning"),
                    match.captured(5) + QStringLiteral(": ") + match.captured(6), QStringLiteral("compiler")});
        return;
    }
    match = gccLike().match(line);
    if (match.hasMatch() && !line.startsWith(QStringLiteral("   Loc:"))) {
        addProblem({match.captured(1).trimmed(), match.captured(2).toInt(), match.captured(3).toInt(),
                    match.captured(4).contains(QStringLiteral("error")) ? QStringLiteral("error") : QStringLiteral("warning"),
                    match.captured(5), QStringLiteral("compiler")});
        return;
    }
    if (line.startsWith(QStringLiteral("CMake Error"))) {
        match = cmakeError().match(line);
        addProblem({match.captured(1), match.captured(2).toInt(), 0, QStringLiteral("error"), match.captured(3).isEmpty() ? line : match.captured(3), QStringLiteral("cmake")});
        return;
    }
    match = ninjaFailed().match(line);
    if (match.hasMatch()) {
        addProblem({QString(), 0, 0, QStringLiteral("error"), QStringLiteral("FAILED: ") + match.captured(1), QStringLiteral("ninja")});
        return;
    }
    match = qtFail().match(line);
    if (match.hasMatch()) {
        m_framework = QStringLiteral("qttest");
        m_failingTests.append(match.captured(1));
        addProblem({QString(), 0, 0, QStringLiteral("failure"), match.captured(1) + QStringLiteral(": ") + match.captured(2), QStringLiteral("test")});
        return;
    }
    match = qtLocation().match(line);
    if (match.hasMatch() && !m_problems.isEmpty() && m_problems.last().source == QStringLiteral("test") && m_problems.last().file.isEmpty()) {
        m_problems.last().file = match.captured(1);
        m_problems.last().line = match.captured(2).toInt();
        return;
    }
    match = qtTotals().match(line);
    if (match.hasMatch()) {
        // A run of several QtTest programs prints one Totals line each.
        m_framework = QStringLiteral("qttest");
        m_passed = std::max<qint64>(m_passed, 0) + match.captured(1).toLongLong();
        m_failed = std::max<qint64>(m_failed, 0) + match.captured(2).toLongLong();
        m_skipped = std::max<qint64>(m_skipped, 0) + match.captured(3).toLongLong();
        return;
    }
    match = ctestFailure().match(line);
    if (match.hasMatch()) {
        m_failingTests.append(match.captured(1));
        addProblem({QString(), 0, 0, QStringLiteral("failure"), match.captured(1) + QStringLiteral(": ") + match.captured(2), QStringLiteral("test")});
        return;
    }
    match = ctestSummary().match(line);
    if (match.hasMatch()) {
        m_framework = QStringLiteral("ctest");
        const qint64 failed = match.captured(1).toLongLong();
        const qint64 total = match.captured(2).toLongLong();
        m_failed = failed;
        m_passed = total - failed;
        m_skipped = 0;
        return;
    }
    match = tapNotOk().match(line);
    if (match.hasMatch()) {
        m_failingTests.append(match.captured(1).left(200));
        addProblem({QString(), 0, 0, QStringLiteral("failure"), match.captured(1), QStringLiteral("test")});
        return;
    }
    match = tapCount().match(line);
    if (match.hasMatch()) {
        if (m_framework.isEmpty()) {
            m_framework = QStringLiteral("tap");
        }
        const QString kind = match.captured(1);
        const qint64 count = match.captured(2).toLongLong();
        if (kind == QStringLiteral("pass")) {
            m_passed = std::max<qint64>(m_passed, 0) + count;
        } else if (kind == QStringLiteral("fail")) {
            m_failed = std::max<qint64>(m_failed, 0) + count;
        } else {
            m_skipped = std::max<qint64>(m_skipped, 0) + count;
        }
        return;
    }
    match = pytestFailed().match(line);
    if (match.hasMatch()) {
        m_failingTests.append(match.captured(1));
        return;
    }
    match = pytestSummary().match(line);
    if (match.hasMatch()) {
        m_framework = QStringLiteral("pytest");
        static const QRegularExpression part(QStringLiteral(R"((\d+) (passed|failed|skipped|error|errors))"));
        auto parts = part.globalMatch(match.captured(1));
        m_passed = m_failed = m_skipped = 0;
        while (parts.hasNext()) {
            const auto item = parts.next();
            const qint64 count = item.captured(1).toLongLong();
            const QString kind = item.captured(2);
            (kind == QStringLiteral("passed") ? m_passed : kind == QStringLiteral("skipped") ? m_skipped : m_failed) += count;
        }
        return;
    }
    match = cargoSummary().match(line);
    if (match.hasMatch()) {
        m_framework = QStringLiteral("cargo");
        m_passed = std::max<qint64>(m_passed, 0) + match.captured(1).toLongLong();
        m_failed = std::max<qint64>(m_failed, 0) + match.captured(2).toLongLong();
        m_skipped = std::max<qint64>(m_skipped, 0) + match.captured(3).toLongLong();
        return;
    }
    match = goFail().match(line);
    if (match.hasMatch()) {
        m_framework = QStringLiteral("go");
        m_failingTests.append(match.captured(1));
        addProblem({QString(), 0, 0, QStringLiteral("failure"), match.captured(1), QStringLiteral("test")});
        return;
    }
    match = npmError().match(line);
    if (match.hasMatch() && m_errors < 3) {
        addProblem({QString(), 0, 0, QStringLiteral("error"), match.captured(1), QStringLiteral("npm")});
    }
}

void Collector::finish()
{
}

QVariantMap Collector::summary() const
{
    QVariantList problems;
    for (const Problem &problem : m_problems) {
        problems.append(problem.toMap());
    }
    QVariantMap result{
        {QStringLiteral("problems"), problems},
        {QStringLiteral("errorCount"), m_errors},
        {QStringLiteral("warningCount"), m_warnings},
        {QStringLiteral("tail"), m_tail},
        {QStringLiteral("lines"), m_lines},
    };
    if (m_passed >= 0 || m_failed >= 0) {
        QStringList failing = m_failingTests.mid(0, 20);
        result.insert(QStringLiteral("tests"), QVariantMap{
            {QStringLiteral("framework"), m_framework},
            {QStringLiteral("passed"), std::max<qint64>(m_passed, 0)},
            {QStringLiteral("failed"), std::max<qint64>(m_failed, 0)},
            {QStringLiteral("skipped"), std::max<qint64>(m_skipped, 0)},
            {QStringLiteral("total"), std::max<qint64>(m_passed, 0) + std::max<qint64>(m_failed, 0) + std::max<qint64>(m_skipped, 0)},
            {QStringLiteral("failing"), failing},
        });
    }
    return result;
}

QVariantMap summarize(const QString &text)
{
    Collector collector;
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        collector.addLine(line);
    }
    collector.finish();
    return collector.summary();
}
}
