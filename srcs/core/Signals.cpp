#include "core/Signals.hpp"

volatile std::sig_atomic_t g_running = 1;

// Only sets the flag: anything more (printing, freeing memory) is not safe inside a
// signal handler. poll() returns -1 when the signal arrives, so the loop sees it at once.
static void stopRunning(int signalNumber)
{
    (void)signalNumber;
    g_running = 0;
}

void setupSignals()
{
    std::signal(SIGINT, stopRunning);
    std::signal(SIGTERM, stopRunning);
    std::signal(SIGPIPE, SIG_IGN);
}
