#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// Turns a command's output into the few facts an agent acts on: the first
// compiler errors with file and line, test counts, the failing tests and
// the last lines. Fed line by line while the command runs, so a 5,000-line
// build log never has to be held in memory or sent to a model; the full log
// stays in the job's artifact file for anyone who needs more.
//
// Recognised: GCC/Clang and MSVC diagnostics, CMake and ninja failures,
// QtTest (Totals, FAIL!), CTest, node:test / TAP, pytest, cargo test, Go
// test, npm errors. Anything else still gets the tail.
namespace CommandDiagnostics
{
struct Problem
{
    QString file;
    int line = 0;
    int column = 0;
    QString severity; // error | warning | failure
    QString message;
    QString source;   // compiler | cmake | ninja | test | npm
    [[nodiscard]] QVariantMap toMap() const;
};

class Collector
{
public:
    explicit Collector(int maxProblems = 12, int tailLines = 20);
    void addLine(const QString &line);
    // The output end, without a trailing newline.
    void finish();

    // {problems [..], errorCount, warningCount, tests {passed, failed,
    // skipped, total, framework, failing [names]} or absent, tail [lines],
    // lines}. Counts are of everything seen, problems only the first ones.
    [[nodiscard]] QVariantMap summary() const;

private:
    void addProblem(Problem problem);

    int m_maxProblems;
    int m_tailLines;
    qint64 m_lines = 0;
    int m_errors = 0;
    int m_warnings = 0;
    QList<Problem> m_problems;
    QStringList m_tail;
    QStringList m_failingTests;
    QString m_framework;
    qint64 m_passed = -1;
    qint64 m_failed = -1;
    qint64 m_skipped = -1;
    QString m_pending;
};

// Convenience: the summary of a whole text.
[[nodiscard]] QVariantMap summarize(const QString &text);
}
