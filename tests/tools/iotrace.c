/*
 * A shared library that is preloaded into the server (LD_PRELOAD) and writes down every
 * call that matters for the rule of the subject: all I/O on sockets and pipes goes through
 * one poll(), and a file descriptor is read or written only after poll() reported it.
 *
 *   cc -shared -fPIC -O2 -o iotrace.so tests/tools/iotrace.c -ldl
 *   IOTRACE_DIR=/tmp/trace LD_PRELOAD=./iotrace.so ./webserv config/default.conf
 *
 * One file per process: $IOTRACE_DIR/iotrace.<pid>.log, one line per call. The lines are
 * checked by tests/tools/check_iotrace.py. Without IOTRACE_DIR nothing is written.
 *
 *   P <caller> <timeout> <result> <watched for reading> <watched for writing> fd:revents ...
 *   A <listening fd> <result>                 accept
 *   R <fd> <kind> <result> <name>             recv, read, ...
 *   W <fd> <kind> <result> <name>             send, write, ...
 *   C <fd>                                    close
 *   X <name>                                  a call that waits and is not poll()
 *
 * <kind> is S for a socket, P for a pipe, F for a regular file, O for anything else.
 * A child made by fork() writes nothing: it is not the server any more.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

static int   g_log = -1;        /* the log file, -1 when nothing is written */
static pid_t g_server = 0;      /* the process the log belongs to */

/* The log is opened on a high descriptor, out of the way of the numbers the server uses. */
__attribute__((constructor)) static void iotrace_start(void)
{
    const char* directory = getenv("IOTRACE_DIR");
    char        path[4096];
    int         fd;

    if (directory == NULL || directory[0] == '\0')
        return;
    g_server = getpid();
    snprintf(path, sizeof(path), "%s/iotrace.%d.log", directory, (int)g_server);
    fd = (int)syscall(SYS_openat, AT_FDCWD, path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0)
        return;
    g_log = (int)syscall(SYS_fcntl, fd, F_DUPFD_CLOEXEC, 500);
    syscall(SYS_close, fd);
}

static int tracing(void)
{
    return g_log >= 0 && getpid() == g_server;
}

static void record(const char* format, ...)
{
    char    line[8192];
    va_list arguments;
    int     length;

    va_start(arguments, format);
    length = vsnprintf(line, sizeof(line) - 1, format, arguments);
    va_end(arguments);
    if (length < 0)
        return;
    if (length > (int)sizeof(line) - 2)
        length = (int)sizeof(line) - 2;
    line[length++] = '\n';
    syscall(SYS_write, g_log, line, (size_t)length);
}

static char kind_of(int fd)
{
    struct stat info;

    if (fstat(fd, &info) != 0)
        return 'O';
    if (S_ISSOCK(info.st_mode))
        return 'S';
    if (S_ISFIFO(info.st_mode))
        return 'P';
    if (S_ISREG(info.st_mode))
        return 'F';
    return 'O';
}

#define REAL(name) ((__typeof__(&name))dlsym(RTLD_NEXT, #name))

/* --- poll --------------------------------------------------------------------------- */

int poll(struct pollfd* fds, nfds_t count, int timeout)
{
    static int (*real)(struct pollfd*, nfds_t, int);
    char       line[8000];
    int        used;
    int        result;
    int        reading = 0;
    int        writing = 0;
    nfds_t     i;

    if (real == NULL)
        real = REAL(poll);
    result = real(fds, count, timeout);
    if (!tracing())
        return result;
    for (i = 0; i < count; ++i)
    {
        if (fds[i].events & POLLIN)
            ++reading;
        if (fds[i].events & POLLOUT)
            ++writing;
    }
    used = snprintf(line, sizeof(line), "P %p %d %d %d %d", __builtin_return_address(0), timeout, result,
                    reading, writing);
    for (i = 0; i < count && used < (int)sizeof(line) - 40; ++i)
    {
        if (fds[i].revents != 0)
            used += snprintf(line + used, sizeof(line) - (size_t)used, " %d:%d", fds[i].fd, (int)fds[i].revents);
    }
    if (i < count)
        used += snprintf(line + used, sizeof(line) - (size_t)used, " more");
    record("%s", line);
    return result;
}

/* --- accept and close ----------------------------------------------------------------- */

int accept(int fd, struct sockaddr* address, socklen_t* length)
{
    static int (*real)(int, struct sockaddr*, socklen_t*);
    int        result;

    if (real == NULL)
        real = REAL(accept);
    result = real(fd, address, length);
    if (tracing())
        record("A %d %d", fd, result);
    return result;
}

int accept4(int fd, struct sockaddr* address, socklen_t* length, int flags)
{
    static int (*real)(int, struct sockaddr*, socklen_t*, int);
    int        result;

    if (real == NULL)
        real = REAL(accept4);
    result = real(fd, address, length, flags);
    if (tracing())
        record("A %d %d", fd, result);
    return result;
}

int close(int fd)
{
    static int (*real)(int);

    if (real == NULL)
        real = REAL(close);
    if (tracing() && fd != g_log)
        record("C %d", fd);
    return real(fd);
}

/* --- reading and writing --------------------------------------------------------------- */

#define TRACE_IO(letter, fd, result, name)                                   \
    do {                                                                     \
        if (tracing() && (fd) > 2 && (fd) != g_log)                          \
            record("%c %d %c %ld %s", letter, fd, kind_of(fd), (long)(result), name); \
    } while (0)

ssize_t recv(int fd, void* buffer, size_t size, int flags)
{
    static ssize_t (*real)(int, void*, size_t, int);
    ssize_t        result;

    if (real == NULL)
        real = REAL(recv);
    result = real(fd, buffer, size, flags);
    TRACE_IO('R', fd, result, "recv");
    return result;
}

ssize_t send(int fd, const void* buffer, size_t size, int flags)
{
    static ssize_t (*real)(int, const void*, size_t, int);
    ssize_t        result;

    if (real == NULL)
        real = REAL(send);
    result = real(fd, buffer, size, flags);
    TRACE_IO('W', fd, result, "send");
    return result;
}

ssize_t read(int fd, void* buffer, size_t size)
{
    static ssize_t (*real)(int, void*, size_t);
    ssize_t        result;

    if (real == NULL)
        real = REAL(read);
    result = real(fd, buffer, size);
    TRACE_IO('R', fd, result, "read");
    return result;
}

ssize_t write(int fd, const void* buffer, size_t size)
{
    static ssize_t (*real)(int, const void*, size_t);
    ssize_t        result;

    if (real == NULL)
        real = REAL(write);
    result = real(fd, buffer, size);
    TRACE_IO('W', fd, result, "write");
    return result;
}

ssize_t recvfrom(int fd, void* buffer, size_t size, int flags, struct sockaddr* address, socklen_t* length)
{
    static ssize_t (*real)(int, void*, size_t, int, struct sockaddr*, socklen_t*);
    ssize_t        result;

    if (real == NULL)
        real = REAL(recvfrom);
    result = real(fd, buffer, size, flags, address, length);
    TRACE_IO('R', fd, result, "recvfrom");
    return result;
}

ssize_t sendto(int fd, const void* buffer, size_t size, int flags, const struct sockaddr* address,
               socklen_t length)
{
    static ssize_t (*real)(int, const void*, size_t, int, const struct sockaddr*, socklen_t);
    ssize_t        result;

    if (real == NULL)
        real = REAL(sendto);
    result = real(fd, buffer, size, flags, address, length);
    TRACE_IO('W', fd, result, "sendto");
    return result;
}

ssize_t recvmsg(int fd, struct msghdr* message, int flags)
{
    static ssize_t (*real)(int, struct msghdr*, int);
    ssize_t        result;

    if (real == NULL)
        real = REAL(recvmsg);
    result = real(fd, message, flags);
    TRACE_IO('R', fd, result, "recvmsg");
    return result;
}

ssize_t sendmsg(int fd, const struct msghdr* message, int flags)
{
    static ssize_t (*real)(int, const struct msghdr*, int);
    ssize_t        result;

    if (real == NULL)
        real = REAL(sendmsg);
    result = real(fd, message, flags);
    TRACE_IO('W', fd, result, "sendmsg");
    return result;
}

ssize_t readv(int fd, const struct iovec* parts, int count)
{
    static ssize_t (*real)(int, const struct iovec*, int);
    ssize_t        result;

    if (real == NULL)
        real = REAL(readv);
    result = real(fd, parts, count);
    TRACE_IO('R', fd, result, "readv");
    return result;
}

ssize_t writev(int fd, const struct iovec* parts, int count)
{
    static ssize_t (*real)(int, const struct iovec*, int);
    ssize_t        result;

    if (real == NULL)
        real = REAL(writev);
    result = real(fd, parts, count);
    TRACE_IO('W', fd, result, "writev");
    return result;
}

/* --- calls that wait and are not poll(): the server must use none of them ---------------- */

int select(int count, fd_set* reading, fd_set* writing, fd_set* errors, struct timeval* timeout)
{
    static int (*real)(int, fd_set*, fd_set*, fd_set*, struct timeval*);

    if (real == NULL)
        real = REAL(select);
    if (tracing())
        record("X select");
    return real(count, reading, writing, errors, timeout);
}

int ppoll(struct pollfd* fds, nfds_t count, const struct timespec* timeout, const sigset_t* mask)
{
    static int (*real)(struct pollfd*, nfds_t, const struct timespec*, const sigset_t*);

    if (real == NULL)
        real = REAL(ppoll);
    if (tracing())
        record("X ppoll");
    return real(fds, count, timeout, mask);
}

unsigned int sleep(unsigned int seconds)
{
    static unsigned int (*real)(unsigned int);

    if (real == NULL)
        real = REAL(sleep);
    if (tracing())
        record("X sleep");
    return real(seconds);
}

int usleep(useconds_t microseconds)
{
    static int (*real)(useconds_t);

    if (real == NULL)
        real = REAL(usleep);
    if (tracing())
        record("X usleep");
    return real(microseconds);
}

int nanosleep(const struct timespec* wanted, struct timespec* left)
{
    static int (*real)(const struct timespec*, struct timespec*);

    if (real == NULL)
        real = REAL(nanosleep);
    if (tracing())
        record("X nanosleep");
    return real(wanted, left);
}
