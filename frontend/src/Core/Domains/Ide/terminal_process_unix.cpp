// TerminalProcess on macOS and Linux: forkpty, a non-blocking master
// descriptor watched by QSocketNotifier, TIOCSWINSZ for resize, SIGHUP to
// hang up, and waitpid to reap the shell.
#include "terminal_process.h"

#include <QSocketNotifier>
#include <QTimer>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#if defined(Q_OS_MACOS)
#include <util.h>
#else
#include <pty.h>
#endif

namespace
{
class UnixTerminalProcess final : public TerminalProcess
{
public:
    UnixTerminalProcess(pid_t pid, int master)
        : m_pid(pid)
        , m_master(master)
    {
        ::fcntl(m_master, F_SETFL, ::fcntl(m_master, F_GETFL) | O_NONBLOCK);
        ::fcntl(m_master, F_SETFD, FD_CLOEXEC);

        m_readNotifier = new QSocketNotifier(m_master, QSocketNotifier::Read, this);
        connect(m_readNotifier, &QSocketNotifier::activated, this, &UnixTerminalProcess::readOutput);
        m_writeNotifier = new QSocketNotifier(m_master, QSocketNotifier::Write, this);
        m_writeNotifier->setEnabled(false);
        connect(m_writeNotifier, &QSocketNotifier::activated, this, &UnixTerminalProcess::flushInput);

        m_exitTimer.setInterval(250);
        connect(&m_exitTimer, &QTimer::timeout, this, &UnixTerminalProcess::checkExit);
        m_exitTimer.start();
    }

    ~UnixTerminalProcess() override
    {
        if (!m_finished && m_pid > 0) {
            ::kill(m_pid, SIGHUP);
        }

        if (m_master >= 0) {
            ::close(m_master);
        }
    }

    qint64 processId() const override { return m_pid; }

    void write(const QByteArray &bytes) override
    {
        if (m_finished) {
            return;
        }

        m_pendingInput += bytes;
        flushInput();
    }

    void resize(int cols, int rows) override
    {
        if (m_finished || m_master < 0) {
            return;
        }

        struct winsize size {};
        size.ws_col = static_cast<unsigned short>(cols);
        size.ws_row = static_cast<unsigned short>(rows);
        ::ioctl(m_master, TIOCSWINSZ, &size);
    }

    void hangUp() override
    {
        if (!m_finished && m_pid > 0) {
            ::kill(m_pid, SIGHUP);
        }
    }

private:
    void flushInput()
    {
        while (!m_pendingInput.isEmpty() && m_master >= 0) {
            const ssize_t written = ::write(m_master, m_pendingInput.constData(), static_cast<size_t>(m_pendingInput.size()));

            if (written > 0) {
                m_pendingInput.remove(0, written);
                continue;
            }

            if (written < 0 && errno == EINTR) {
                continue;
            }

            if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                m_writeNotifier->setEnabled(true);
                return;
            }

            m_pendingInput.clear();
            break;
        }

        m_writeNotifier->setEnabled(false);
    }

    void readOutput()
    {
        char buffer[65536];
        QByteArray bytes;
        bool ended = false;

        while (true) {
            const ssize_t count = ::read(m_master, buffer, sizeof buffer);

            if (count > 0) {
                bytes.append(buffer, count);
                continue;
            }

            if (count < 0 && errno == EINTR) {
                continue;
            }

            if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                break;
            }

            // EOF or EIO: the shell side of the pty is gone.
            ended = true;
            break;
        }

        if (!bytes.isEmpty()) {
            emit output(bytes);
        }

        if (ended) {
            m_readNotifier->setEnabled(false);
            checkExit();
        }
    }

    void checkExit()
    {
        if (m_finished || m_pid <= 0) {
            return;
        }

        // Reap once and keep the status: draining the last output below
        // calls back into checkExit when it reaches EOF, and a second
        // waitpid would only answer ECHILD and lose the exit code.
        if (!m_reaped) {
            int status = 0;
            const pid_t result = ::waitpid(m_pid, &status, WNOHANG);

            if (result == 0) {
                return;
            }

            if (result < 0 && errno == EINTR) {
                return;
            }

            m_reaped = true;
            m_waitResult = result;
            m_waitStatus = status;
        }

        if (m_readNotifier->isEnabled()) {
            readOutput();

            if (m_finished) {
                return;
            }
        }

        m_finished = true;
        m_exitTimer.stop();
        m_readNotifier->setEnabled(false);
        m_writeNotifier->setEnabled(false);
        const int exitCode = m_waitResult > 0 && WIFEXITED(m_waitStatus) ? WEXITSTATUS(m_waitStatus) : 0;
        const int signal = m_waitResult > 0 && WIFSIGNALED(m_waitStatus) ? WTERMSIG(m_waitStatus) : 0;
        emit finished(exitCode, signal);
    }

    pid_t m_pid;
    int m_master;
    QSocketNotifier *m_readNotifier = nullptr;
    QSocketNotifier *m_writeNotifier = nullptr;
    QTimer m_exitTimer;
    QByteArray m_pendingInput;
    bool m_finished = false;
    bool m_reaped = false;
    pid_t m_waitResult = 0;
    int m_waitStatus = 0;
};
} // namespace

std::unique_ptr<TerminalProcess> TerminalProcess::start(const Start &request)
{
    // Everything the child needs is built before fork(): only async-signal-safe
    // calls are allowed after it in a threaded process.
    std::vector<std::string> argumentStorage{request.program.toStdString()};
    std::vector<std::string> environmentStorage;

    for (const QString &argument : request.arguments) {
        argumentStorage.push_back(argument.toStdString());
    }

    for (const QString &entry : request.environment) {
        environmentStorage.push_back(entry.toStdString());
    }

    std::vector<char *> arguments;
    std::vector<char *> environment;

    for (std::string &argument : argumentStorage) {
        arguments.push_back(argument.data());
    }

    for (std::string &entry : environmentStorage) {
        environment.push_back(entry.data());
    }

    arguments.push_back(nullptr);
    environment.push_back(nullptr);
    const std::string workingDirectory = request.workingDirectory.toStdString();
    const long descriptorLimit = std::min<long>(sysconf(_SC_OPEN_MAX) > 0 ? sysconf(_SC_OPEN_MAX) : 1024, 10240);

    struct winsize size {};
    size.ws_col = static_cast<unsigned short>(request.cols);
    size.ws_row = static_cast<unsigned short>(request.rows);
    int master = -1;
    const pid_t pid = forkpty(&master, nullptr, nullptr, &size);

    if (pid < 0) {
        throw StartError("forkpty failed");
    }

    if (pid == 0) {
        sigset_t signalMask;
        sigemptyset(&signalMask);
        sigprocmask(SIG_SETMASK, &signalMask, nullptr);

        for (int signal = 1; signal < NSIG; ++signal) {
            ::signal(signal, SIG_DFL);
        }

        for (long descriptor = 3; descriptor < descriptorLimit; ++descriptor) {
            ::close(static_cast<int>(descriptor));
        }

        if (::chdir(workingDirectory.c_str()) != 0) {
            _exit(1);
        }

        ::execve(arguments.front(), arguments.data(), environment.data());
        _exit(1);
    }

    return std::make_unique<UnixTerminalProcess>(pid, master);
}
