#!/bin/bash
# The I/O rule of the subject, checked on the running server: every read and write on a
# socket or a pipe comes after the one poll() reported that descriptor, once per round.
#
#   tests/tools/run_io_audit.sh             the end-to-end tests under the tracer, then the check
#   tests/tools/run_io_audit.sh canaries    proves the check: servers that break the rule on
#                                           purpose (built from a changed copy of the sources)
#                                           have to be caught
#   tests/tools/run_io_audit.sh tester [tester] [cgi_tester]
#                                           the tester of the 42 subject under the tracer
#                                           (see tests/run_42_tester.sh), then the check
#
# The tracer is tests/tools/iotrace.c, the check is tests/tools/check_iotrace.py.
cd "$(dirname "$0")/../.." || exit 1

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

if ! cc -shared -fPIC -O2 -o "$WORK/iotrace.so" tests/tools/iotrace.c -ldl; then
    echo "the tracer does not build"
    exit 1
fi
if ! make > /dev/null; then
    echo "make FAILED"
    exit 1
fi

if [ "$1" = "tester" ]; then
    mkdir "$WORK/traces"
    echo "--- the 42 tester, traced"
    WEBSERV_PRELOAD="$WORK/iotrace.so" IOTRACE_DIR="$WORK/traces" tests/run_42_tester.sh "${@:2}" | tail -6
    tester_status=${PIPESTATUS[0]}
    echo "--- the traces"
    python3 tests/tools/check_iotrace.py "$WORK/traces"
    check_status=$?
    [ "$tester_status" -eq 0 ] && [ "$check_status" -eq 0 ]
    exit
fi

if [ "$1" != "canaries" ]; then
    mkdir "$WORK/traces"
    echo "--- the end-to-end tests, traced"
    WEBSERV_PRELOAD="$WORK/iotrace.so" IOTRACE_DIR="$WORK/traces" \
        python3 -m unittest discover -s tests/e2e > "$WORK/tests.log" 2>&1
    tests_status=$?
    # A clean run is three lines; a run with a failure shows every failing test in full.
    if [ "$tests_status" -eq 0 ]; then
        tail -3 "$WORK/tests.log"
    elif grep -q "^======" "$WORK/tests.log"; then
        sed -n '/^======/,$p' "$WORK/tests.log"
    else
        tail -30 "$WORK/tests.log"
    fi
    echo "--- the traces"
    python3 tests/tools/check_iotrace.py "$WORK/traces"
    check_status=$?
    [ "$tests_status" -eq 0 ] && [ "$check_status" -eq 0 ]
    exit
fi

# A few requests of every kind against the server binary $1, traced into the directory $2.
few_requests() {
    WEBSERV_BIN="$1" WEBSERV_PRELOAD="$WORK/iotrace.so" IOTRACE_DIR="$2" python3 - << 'PYTHON' > /dev/null 2>&1
import sys
sys.path.insert(0, "tests/e2e")
import harness

site = harness.Site()
server = site.start_server()
try:
    for method, target, body in (("GET", "/", None), ("POST", "/uploads/canary.txt", b"canary"),
                                 ("GET", "/cgi-bin/hello.py", None), ("POST", "/cgi-bin/form.py", b"a=1")):
        try:
            with harness.Connection(site.port, timeout=3) as connection:
                connection.request(method, target, body=body)
        except (harness.HttpError, OSError):
            pass                    # a server that breaks the rule may also break the answer
finally:
    server.kill()
    site.remove()
PYTHON
}

# A copy of the sources with one line added after the line that contains $2, built as $1/webserv.
mutant() {
    mkdir -p "$1"
    cp -r Makefile srcs "$1"
    python3 - "$1/$3" "$2" "$4" << 'PYTHON' || return 1
import sys
path, anchor, addition = sys.argv[1:4]
lines = open(path).read().split("\n")
places = [index for index, line in enumerate(lines) if anchor in line]
if len(places) != 1:
    sys.exit("the line to change was found %d times in %s: %r" % (len(places), path, anchor))
lines.insert(places[0] + 1, addition)
open(path, "w").write("\n".join(lines))
PYTHON
    make -s -C "$1" > "$1/build.log" 2>&1 || { echo "the changed copy does not build:"; tail -5 "$1/build.log"; return 1; }
}

failed=0
expect() {      # expect <caught|clean> <name> <binary>
    mkdir -p "$WORK/trace_$2"
    few_requests "$3" "$WORK/trace_$2"
    python3 tests/tools/check_iotrace.py "$WORK/trace_$2" > "$WORK/check_$2.log" 2>&1
    status=$?
    violations=$(grep -c "line [0-9]*:" "$WORK/check_$2.log")
    if [ "$1" = "clean" ] && [ "$status" -eq 0 ]; then
        echo "OK    $2: no violation ($(grep -o '[0-9]* calls of poll()' "$WORK/check_$2.log" | head -1))"
    elif [ "$1" = "caught" ] && [ "$status" -ne 0 ] && [ "$violations" -gt 0 ]; then
        echo "OK    $2: caught ($(grep 'line [0-9]*:' "$WORK/check_$2.log" | head -1 | sed 's/^ *line [0-9]*: //'))"
    else
        echo "FAIL  $2: expected $1"
        cat "$WORK/check_$2.log"
        failed=1
    fi
}

echo "--- the server as it is"
expect clean "unchanged server" "$PWD/webserv"

echo "--- servers that break the rule on purpose"
mutant "$WORK/second_recv" "const ssize_t received = recv(_fd, buffer, sizeof(buffer), 0);" \
       srcs/core/Client.cpp "    recv(_fd, buffer, 0, 0);" \
    && expect caught "a second recv() in the same round" "$WORK/second_recv/webserv" || failed=1
mutant "$WORK/recv_without_poll" "_clients[fd] = client;" \
       srcs/core/ServerManager.cpp "        client->readOnce();" \
    && expect caught "recv() right after accept(), without poll()" "$WORK/recv_without_poll/webserv" || failed=1
mutant "$WORK/send_without_poll" "// the response gets a whole timeout to be sent" \
       srcs/core/Client.cpp "    send(_fd, _sendBuffer.data(), _sendBuffer.size(), 0);" \
    && expect caught "send() as soon as the answer is ready, without poll()" "$WORK/send_without_poll/webserv" || failed=1
mutant "$WORK/second_pipe_read" "const ssize_t received = read(_stdoutFd, buffer, sizeof(buffer));" \
       srcs/cgi/CgiProcess.cpp "    if (received > 0) { char more[16]; if (read(_stdoutFd, more, sizeof(more)) > 0) _output.append(more, 1); }" \
    && expect caught "a second read() of a CGI pipe in the same round" "$WORK/second_pipe_read/webserv" || failed=1

echo
if [ "$failed" -eq 0 ]; then echo "== the check catches every broken server"; else echo "== the check FAILED"; fi
exit "$failed"
