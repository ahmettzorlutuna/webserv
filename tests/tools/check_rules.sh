#!/bin/bash
# Checks the rules of the subject that can be read from the sources and from the binary:
# one poll(), no errno after I/O, only the allowed functions, fork only for CGI, the flags
# and the rules of the Makefile, no relinking. One line per rule; exit status 0 when all hold.
#
#   tests/tools/check_rules.sh             the checks
#   tests/tools/check_rules.sh canaries    proves them: copies of the sources that break one
#                                          rule each have to be caught
cd "$(dirname "$0")/../.." || exit 1

# One line that breaks a rule is added to a file of a copy of the sources; the checks of the
# copy (only the ones that read the sources: SOURCES_ONLY) must fail with the expected line.
if [ "$1" = "canaries" ]; then
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    missed=0
    canary() {      # canary <file> <line to add> <text the failure must contain>
        copy="$work/copy"
        rm -rf "$copy"
        mkdir -p "$copy/tests/tools"
        cp -r Makefile srcs "$copy"
        cp tests/tools/check_rules.sh "$copy/tests/tools"
        echo "$2" >> "$copy/$1"
        if SOURCES_ONLY=1 "$copy/tests/tools/check_rules.sh" 2> /dev/null | grep -q "^FAIL  .*$3"; then
            echo "OK    caught: $2"
        else
            echo "FAIL  not caught: $2"
            missed=$((missed + 1))
        fi
    }
    canary srcs/core/Client.cpp "static void again() { poll(NULL, 0, 0); }" "poll() is called in one place"
    canary srcs/core/Poller.cpp "static void old() { select(0, NULL, NULL, NULL, NULL); }" "select() is not used"
    canary srcs/core/Poller.cpp "static void nap() { usleep(10); }" "usleep() is not used"
    canary srcs/http/RequestParser.cpp "static void more(int fd, char* b) { recv(fd, b, 1, 0); }" "recv() is called in one place"
    canary srcs/http/HttpResponse.cpp "static void out(int fd) { send(fd, \"x\", 1, 0); }" "send() is called in one place"
    canary srcs/core/Client.cpp "static void peek(int fd, char* b) { read(fd, b, 1); }" "read() is called in one place"
    canary srcs/core/Client.cpp "static bool again() { return errno == EAGAIN; }" "errno is only passed to strerror"
    canary srcs/core/ServerManager.cpp "static void why() { std::strerror(errno); }" "errno is not used where sockets"
    canary srcs/core/ServerManager.cpp "static int twice() { return fork(); }" "fork() is only in CgiProcess"
    canary srcs/core/ListenSocket.cpp "static int flags(int fd) { return fcntl(fd, F_GETFL); }" "fcntl() is only used as"
    echo
    if [ "$missed" -eq 0 ]; then echo "== every broken copy is caught"; else echo "== $missed broken cop(ies) NOT caught"; fi
    [ "$missed" -eq 0 ]
    exit
fi

failures=0
ok()   { echo "OK    $1"; }
fail() { echo "FAIL  $1"; failures=$((failures + 1)); }
check() { if [ "$2" = "$3" ]; then ok "$1"; else fail "$1 (expected: $3, found: $2)"; fi; }

# The sources as "file:line:code", without the text of string literals and // comments:
# a log message like "fork() failed" is not a call.
code() { grep -rn "" srcs --include='*.cpp' --include='*.hpp' | sed -E 's/"([^"\\]|\\.)*"/""/g; s|//.*$||'; }
# How many lines of code call the function $1.
calls() { code | grep -cE "(^|[^A-Za-z0-9_:.>])$1[[:space:]]*\("; }
# The files with a line of code that calls the function $1.
callers() { code | grep -E "(^|[^A-Za-z0-9_:.>])$1[[:space:]]*\(" | cut -d: -f1 | sort -u | tr '\n' ' ' | sed 's/ $//'; }

if [ -z "$SOURCES_ONLY" ]; then
echo "--- Makefile"
grep -qE '^CXXFLAGS[[:space:]]*:?=.*-Wall' Makefile && grep -qE '^CXXFLAGS.*-Wextra' Makefile \
    && grep -qE '^CXXFLAGS.*-Werror' Makefile && grep -qE '^CXXFLAGS.*-std=c\+\+98' Makefile \
    && ok "CXXFLAGS has -Wall -Wextra -Werror -std=c++98" || fail "CXXFLAGS misses a required flag"
grep -qE '^CXX[[:space:]]*:?=[[:space:]]*c\+\+[[:space:]]*$' Makefile && ok "the compiler is c++" || fail "the compiler is not c++"
for rule in all clean fclean re '\$\(NAME\)'; do
    grep -qE "^$rule[[:space:]]*:" Makefile && ok "rule $rule" || fail "rule $rule is missing"
done
if make > /dev/null 2>&1; then ok "make"; else fail "make"; fi
check "a second make does nothing" "$(make 2>&1 | grep -c 'Nothing to be done')" "1"
binary_time=$(stat -c %Y webserv 2>/dev/null || stat -f %m webserv)
make > /dev/null 2>&1
check "a second make does not relink" "$(stat -c %Y webserv 2>/dev/null || stat -f %m webserv)" "$binary_time"
fi

echo "--- one poll() for every I/O"
check "poll() is called in one place" "$(calls poll)" "1"
for other in select epoll_wait epoll_create epoll_ctl kqueue kevent ppoll pselect; do
    check "$other() is not used" "$(calls $other)" "0"
done
for waiting in sleep usleep nanosleep; do
    check "$waiting() is not used" "$(calls $waiting)" "0"
done
check "recv() is called in one place" "$(calls recv)" "1"
check "send() is called in one place" "$(calls send)" "1"
check "accept() is called in one place" "$(calls accept)" "1"
check "read() is called in one place (the CGI output)" "$(callers read)" "srcs/cgi/CgiProcess.cpp"
check "write() is called in one place (the CGI input)" "$(callers write)" "srcs/cgi/CgiProcess.cpp"
check "recv() and send() are only in the Client" "$(callers recv) $(callers send)" "srcs/core/Client.cpp srcs/core/Client.cpp"

echo "--- errno"
# errno may explain a failed startup or a failed pipe()/fork() in a log line, nothing else.
bad_errno=$(code | grep -E '\berrno\b' | grep -vE 'strerror\(errno\)' | grep -vE '#include' | cut -d: -f1,2)
check "errno is only passed to strerror()" "$bad_errno" ""
check "errno is not used where sockets are read or written" \
      "$(code | grep -E '\berrno\b' | cut -d: -f1 | sort -u | grep -cE 'Client|ServerManager|Poller')" "0"

echo "--- processes"
check "fork() is only in CgiProcess" "$(callers fork)" "srcs/cgi/CgiProcess.cpp"
check "execve() is only in CgiProcess" "$(callers execve)" "srcs/cgi/CgiProcess.cpp"
bad_fcntl=$(code | grep -E '(^|[^A-Za-z0-9_])fcntl[[:space:]]*\(' | grep -vE 'fcntl\([^,]+, F_SETFL, O_NONBLOCK\)' | cut -d: -f1,2)
check "fcntl() is only used as fcntl(fd, F_SETFL, O_NONBLOCK)" "$bad_fcntl" ""

if [ -z "$SOURCES_ONLY" ]; then
echo "--- the binary"
if command -v nm > /dev/null 2>&1 && [ -x webserv ]; then
    # The external functions of the subject, then what the C++ standard library exposes of C.
    # (__errno_location is errno; __xstat is the name stat() has in a glibc older than 2.33.)
    allowed="execve pipe strerror gai_strerror __errno_location dup dup2 fork socketpair htons htonl
             ntohs ntohl select poll epoll_create epoll_ctl epoll_wait kqueue kevent socket accept listen
             send recv shutdown chdir bind connect getaddrinfo freeaddrinfo setsockopt getsockname
             getprotobyname fcntl close read write waitpid kill signal access stat __xstat __xstat64
             open opendir readdir closedir
             memchr memcmp memcpy memmove memset strchr strlen strcmp isspace isdigit isalnum isalpha
             tolower toupper time difftime gmtime strftime exit remove abort"
    imported=$(nm -D --undefined-only webserv | awk '{print $NF}' | sed 's/@.*//' \
               | grep -vE '^(_Z|__cxa_|__gxx_|_Unwind_|__gmon_start__|_ITM_|__libc_start_main|__stack_chk_fail|__dso_handle)' | sort -u)
    unknown=""
    for symbol in $imported; do
        case " $(echo $allowed) " in
            *" $symbol "*) ;;
            *) unknown="$unknown $symbol" ;;
        esac
    done
    check "every imported function is allowed" "$(echo $unknown)" ""
    libraries=$(ldd webserv 2>/dev/null | awk '{print $1}' | grep -vE 'linux-vdso|ld-linux|libstdc\+\+|libm\.|libgcc_s|libc\.' | tr '\n' ' ')
    check "no external library is linked" "$(echo $libraries)" ""
else
    echo "SKIP  nm is not available: the imported functions are not checked"
fi

echo "--- other compilers"
for compiler in g++ clang++; do
    if ! command -v $compiler > /dev/null 2>&1; then
        echo "SKIP  $compiler is not installed"
        continue
    fi
    copy=$(mktemp -d)
    cp -r Makefile srcs "$copy"
    if make -C "$copy" CXX=$compiler > "$copy/build.log" 2>&1; then
        ok "builds with $compiler ($($compiler -dumpversion))"
    else
        fail "does not build with $compiler"
        grep -E 'error|warning' "$copy/build.log" | head -5
    fi
    rm -rf "$copy"
done
fi

echo
if [ "$failures" -eq 0 ]; then echo "== every rule holds"; else echo "== $failures rule(s) broken"; fi
[ "$failures" -eq 0 ]
