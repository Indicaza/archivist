// TerminalProcess on Windows: a pseudoconsole (ConPTY, Windows 10 1809+).
// The shell's console is drawn into a pipe as VT sequences, which xterm.js
// renders as on macOS and Linux. Reading and writing the pipes happen on two
// worker threads, so a busy or stuck shell never blocks the UI thread.
#include "terminal_process.h"

#include <QDir>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QWinEventNotifier>

#ifndef NOMINMAX
#define NOMINMAX
#endif
// The pseudoconsole API is declared for Windows 10 1809 (RS5) and later.
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000006
#endif
#include <windows.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace
{
// Same quoting rules as CommandLineToArgvW / the MSVC runtime.
QString quoteArgument(const QString &argument)
{
    if (!argument.isEmpty() && !argument.contains(QRegularExpression(QStringLiteral("[\\s\"]")))) {
        return argument;
    }

    QString quoted = QStringLiteral("\"");
    int backslashes = 0;

    for (const QChar character : argument) {
        if (character == QLatin1Char('\\')) {
            ++backslashes;
            continue;
        }

        if (character == QLatin1Char('"')) {
            quoted += QString(backslashes * 2 + 1, QLatin1Char('\\'));
        } else {
            quoted += QString(backslashes, QLatin1Char('\\'));
        }

        backslashes = 0;
        quoted += character;
    }

    quoted += QString(backslashes * 2, QLatin1Char('\\'));
    quoted += QLatin1Char('"');
    return quoted;
}

// KEY=value\0...\0\0, sorted case-insensitively as Windows expects.
std::wstring environmentBlock(QStringList entries)
{
    std::sort(entries.begin(), entries.end(), [](const QString &a, const QString &b) {
        return a.section(QLatin1Char('='), 0, 0).compare(b.section(QLatin1Char('='), 0, 0), Qt::CaseInsensitive) < 0;
    });

    std::wstring block;

    for (const QString &entry : std::as_const(entries)) {
        block += entry.toStdWString();
        block.push_back(L'\0');
    }

    block.push_back(L'\0');
    return block;
}

COORD sizeOf(int cols, int rows)
{
    return {static_cast<SHORT>(std::clamp(cols, 2, 500)), static_cast<SHORT>(std::clamp(rows, 2, 500))};
}

class WindowsTerminalProcess final : public TerminalProcess
{
public:
    WindowsTerminalProcess(HPCON console, HANDLE input, HANDLE output, PROCESS_INFORMATION process)
        : m_console(console)
        , m_input(input)
        , m_output(output)
        , m_process(process.hProcess)
        , m_pid(process.dwProcessId)
    {
        ::CloseHandle(process.hThread);

        m_exitNotifier = new QWinEventNotifier(m_process, this);
        connect(m_exitNotifier, &QWinEventNotifier::activated, this, [this]() { processExited(); });

        m_hangUpTimer.setSingleShot(true);
        m_hangUpTimer.setInterval(3000);
        connect(&m_hangUpTimer, &QTimer::timeout, this, [this]() {
            if (!m_exited) {
                ::TerminateProcess(m_process, 1);
            }
        });

        const QPointer<WindowsTerminalProcess> self(this);
        m_reader = std::thread([this, self]() { readLoop(self); });
        m_writer = std::thread([this]() { writeLoop(); });
    }

    ~WindowsTerminalProcess() override
    {
        if (!m_exited) {
            ::TerminateProcess(m_process, 1);
        }

        closeConsole();
        stopWriter();

        if (m_reader.joinable()) {
            // Closing the console broke the pipe, which ends the read.
            m_reader.join();
        }

        ::CloseHandle(m_output);
        ::CloseHandle(m_process);
    }

    qint64 processId() const override { return m_pid; }

    void write(const QByteArray &bytes) override
    {
        if (m_exited || bytes.isEmpty()) {
            return;
        }

        {
            const std::lock_guard lock(m_writeMutex);
            m_writes.push_back(bytes);
        }

        m_writeReady.notify_one();
    }

    void resize(int cols, int rows) override
    {
        if (!m_exited && m_console) {
            ::ResizePseudoConsole(m_console, sizeOf(cols, rows));
        }
    }

    // Closing the pseudoconsole sends the shell CTRL_CLOSE_EVENT, as closing
    // a console window does. A shell that ignores it is ended after 3 s.
    void hangUp() override
    {
        if (m_exited) {
            return;
        }

        closeConsole();
        m_hangUpTimer.start();
    }

private:
    void readLoop(QPointer<WindowsTerminalProcess> self)
    {
        char buffer[65536];

        for (;;) {
            DWORD count = 0;

            if (!::ReadFile(m_output, buffer, sizeof buffer, &count, nullptr) || count == 0) {
                break;
            }

            const QByteArray bytes(buffer, static_cast<qsizetype>(count));
            QMetaObject::invokeMethod(this, [self, bytes]() {
                if (self) {
                    emit self->output(bytes);
                }
            }, Qt::QueuedConnection);
        }

        QMetaObject::invokeMethod(this, [self]() {
            if (self) {
                self->outputEnded();
            }
        }, Qt::QueuedConnection);
    }

    void writeLoop()
    {
        for (;;) {
            QByteArray bytes;

            {
                std::unique_lock lock(m_writeMutex);
                m_writeReady.wait(lock, [this]() { return m_stopWriting || !m_writes.empty(); });

                if (m_stopWriting) {
                    return;
                }

                bytes = m_writes.front();
                m_writes.pop_front();
            }

            for (qsizetype offset = 0; offset < bytes.size();) {
                DWORD written = 0;

                if (!::WriteFile(m_input, bytes.constData() + offset, static_cast<DWORD>(bytes.size() - offset), &written, nullptr)) {
                    return;
                }

                offset += written;
            }
        }
    }

    void stopWriter()
    {
        if (!m_writer.joinable()) {
            return;
        }

        {
            const std::lock_guard lock(m_writeMutex);
            m_stopWriting = true;
        }

        // A write still blocked on a full pipe fails once the console has
        // closed, which every caller does first.
        m_writeReady.notify_one();
        m_writer.join();
        ::CloseHandle(m_input);
        m_input = INVALID_HANDLE_VALUE;
    }

    void closeConsole()
    {
        if (m_console) {
            // Flushes the last output into the pipe, then breaks it, which
            // ends the reader.
            ::ClosePseudoConsole(m_console);
            m_console = nullptr;
        }
    }

    void processExited()
    {
        m_exitNotifier->setEnabled(false);
        DWORD code = 0;
        ::GetExitCodeProcess(m_process, &code);
        m_exitCode = static_cast<int>(code);
        m_processEnded = true;
        m_hangUpTimer.stop();
        // The reader delivers what is left and then reports the end.
        closeConsole();
        finishIfDone();
    }

    void outputEnded()
    {
        m_outputEnded = true;
        finishIfDone();
    }

    void finishIfDone()
    {
        if (m_exited || !m_processEnded || !m_outputEnded) {
            return;
        }

        m_exited = true;
        stopWriter();
        emit finished(m_exitCode, 0);
    }

    HPCON m_console;
    HANDLE m_input;
    HANDLE m_output;
    HANDLE m_process;
    qint64 m_pid;
    QWinEventNotifier *m_exitNotifier = nullptr;
    QTimer m_hangUpTimer;
    std::thread m_reader;
    std::thread m_writer;
    std::mutex m_writeMutex;
    std::condition_variable m_writeReady;
    std::deque<QByteArray> m_writes;
    bool m_stopWriting = false;
    bool m_processEnded = false;
    bool m_outputEnded = false;
    bool m_exited = false;
    int m_exitCode = 0;
};

[[noreturn]] void fail(const char *step)
{
    throw TerminalProcess::StartError(std::string(step) + " failed (Windows error " + std::to_string(::GetLastError()) + ")");
}
} // namespace

std::unique_ptr<TerminalProcess> TerminalProcess::start(const Start &request)
{
    HANDLE inputRead = nullptr;
    HANDLE inputWrite = nullptr;
    HANDLE outputRead = nullptr;
    HANDLE outputWrite = nullptr;

    if (!::CreatePipe(&inputRead, &inputWrite, nullptr, 0)) {
        fail("CreatePipe");
    }

    if (!::CreatePipe(&outputRead, &outputWrite, nullptr, 0)) {
        ::CloseHandle(inputRead);
        ::CloseHandle(inputWrite);
        fail("CreatePipe");
    }

    HPCON console = nullptr;
    const HRESULT created = ::CreatePseudoConsole(sizeOf(request.cols, request.rows), inputRead, outputWrite, 0, &console);
    // The pseudoconsole holds its own copies of these ends.
    ::CloseHandle(inputRead);
    ::CloseHandle(outputWrite);

    if (FAILED(created)) {
        ::CloseHandle(inputWrite);
        ::CloseHandle(outputRead);
        throw StartError("CreatePseudoConsole failed (HRESULT " + std::to_string(static_cast<long>(created)) + ")");
    }

    const auto abandon = [&](const char *step) {
        const DWORD error = ::GetLastError();
        ::ClosePseudoConsole(console);
        ::CloseHandle(inputWrite);
        ::CloseHandle(outputRead);
        ::SetLastError(error);
        fail(step);
    };

    SIZE_T attributeSize = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
    std::string attributeStorage(attributeSize, '\0');
    auto *attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());

    if (!::InitializeProcThreadAttributeList(attributes, 1, 0, &attributeSize)) {
        abandon("InitializeProcThreadAttributeList");
    }

    if (!::UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, console, sizeof(console), nullptr, nullptr)) {
        ::DeleteProcThreadAttributeList(attributes);
        abandon("UpdateProcThreadAttribute");
    }

    STARTUPINFOEXW startup {};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributes;
    // Without this the shell inherits Archivist's own standard handles when
    // they are redirected (a launcher's or test runner's pipes) instead of
    // the pseudo console: PowerShell then reads EOF and exits at once.
    // Null handles make the console's own handles the shell's stdio.
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = nullptr;
    startup.StartupInfo.hStdOutput = nullptr;
    startup.StartupInfo.hStdError = nullptr;

    QStringList parts{quoteArgument(QDir::toNativeSeparators(request.program))};

    for (const QString &argument : request.arguments) {
        parts.append(quoteArgument(argument));
    }

    std::wstring commandLine = parts.join(QLatin1Char(' ')).toStdWString();
    std::wstring environment = environmentBlock(request.environment);
    const std::wstring program = QDir::toNativeSeparators(request.program).toStdWString();
    const std::wstring directory = QDir::toNativeSeparators(request.workingDirectory).toStdWString();
    PROCESS_INFORMATION process {};

    const BOOL started = ::CreateProcessW(
        program.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, environment.data(),
        directory.empty() ? nullptr : directory.c_str(), &startup.StartupInfo, &process);
    ::DeleteProcThreadAttributeList(attributes);

    if (!started) {
        abandon("CreateProcess");
    }

    return std::make_unique<WindowsTerminalProcess>(console, inputWrite, outputRead, process);
}
