// TerminalProcess on Windows. Until the ConPTY transport lands (M1 4f), a
// terminal cannot start here: the IDE shows "Terminal unavailable" and the
// rest of the app builds and runs.
#include "terminal_process.h"

std::unique_ptr<TerminalProcess> TerminalProcess::start(const Start &)
{
    throw StartError("the Windows terminal (ConPTY) is not implemented yet");
}
