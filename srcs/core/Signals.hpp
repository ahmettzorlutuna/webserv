#ifndef SIGNALS_HPP
#define SIGNALS_HPP

#include <csignal>

// 1 while the server runs; SIGINT (Ctrl+C) and SIGTERM set it to 0 and the event
// loop stops at the end of its iteration. The only global variable of the project.
extern volatile std::sig_atomic_t g_running;

// SIGINT and SIGTERM stop the server cleanly. SIGPIPE is ignored: a client that
// disconnects while we send makes send() return -1 instead of killing the server.
void setupSignals();

#endif
