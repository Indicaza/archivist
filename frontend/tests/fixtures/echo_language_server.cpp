// A stand-in language server for core-ide-test: copies stdin to stdout
// byte for byte until stdin closes, the way `cat` did, on every platform.
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

int main()
{
    char buffer[4096];

    for (;;) {
#ifdef _WIN32
        DWORD count = 0;
        if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), buffer, sizeof buffer, &count, nullptr) || count == 0) {
            return 0;
        }
        for (DWORD written = 0; written < count;) {
            DWORD step = 0;
            if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), buffer + written, count - written, &step, nullptr)) {
                return 1;
            }
            written += step;
        }
#else
        const ssize_t count = ::read(0, buffer, sizeof buffer);
        if (count <= 0) {
            return 0;
        }
        for (ssize_t written = 0; written < count;) {
            const ssize_t step = ::write(1, buffer + written, static_cast<size_t>(count - written));
            if (step < 0) {
                return 1;
            }
            written += step;
        }
#endif
    }
}
