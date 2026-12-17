#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>
#include <stdexcept>

// The platform half of an IDE terminal: one shell on a pseudo-terminal.
// TerminalSession owns the protocol, scrollback and lifetime; this class only
// moves bytes and reports the exit. Unix uses forkpty
// (terminal_process_unix.cpp); Windows uses ConPTY (M1 4f).
class TerminalProcess : public QObject
{
    Q_OBJECT

public:
    struct Start
    {
        QString program;
        QStringList arguments;
        QStringList environment; // KEY=value, the whole environment
        QString workingDirectory;
        int cols = 120;
        int rows = 30;
    };

    class StartError final : public std::runtime_error
    {
    public:
        using std::runtime_error::runtime_error;
    };

    // Starts the shell. Throws StartError when it cannot.
    [[nodiscard]] static std::unique_ptr<TerminalProcess> start(const Start &request);

    ~TerminalProcess() override = default;

    [[nodiscard]] virtual qint64 processId() const = 0;
    // Queues input; never blocks the caller.
    virtual void write(const QByteArray &bytes) = 0;
    virtual void resize(int cols, int rows) = 0;
    // Asks the shell to end, as closing a terminal window does. `finished`
    // follows once it has.
    virtual void hangUp() = 0;

signals:
    // Raw bytes from the terminal, in order.
    void output(const QByteArray &bytes);
    // Emitted once, after the last output. `signal` is 0 unless a signal
    // ended the shell (Unix only).
    void finished(int exitCode, int signal);

protected:
    TerminalProcess() = default;
};
