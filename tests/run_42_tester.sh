#!/bin/bash
# Runs the tester of the 42 subject against ./webserv and says whether it passed.
#
#   tests/run_42_tester.sh [tester] [cgi_tester]      (default: ./tester and ./cgi_tester)
#   PORT=9090 tests/run_42_tester.sh                  (default port: 8080)
#   WEBSERV_PRELOAD=lib.so tests/run_42_tester.sh     (a library preloaded into the server
#                                                      only: see tests/tools/run_io_audit.sh)
#
# The two programs come from the subject page (on Linux: ubuntu_tester and
# ubuntu_cgi_tester); they are not part of this repository. The script builds what the
# tester asks for in a temporary directory: the YoupiBanane files and a configuration with
# the absolute paths of this machine. Then it starts the server, presses "enter" for the
# tester and stops the server again. The tester posts bodies of 100 MB, 20 of them at the
# same time at the end: it takes about four minutes and the server needs several GB of
# memory meanwhile.
cd "$(dirname "$0")/.." || exit 1

TESTER=${1:-./tester}
CGI_TESTER=${2:-./cgi_tester}
PORT=${PORT:-8080}

for program in "$TESTER" "$CGI_TESTER"; do
    if [ ! -x "$program" ]; then
        echo "$program is missing or not executable: download it from the subject page"
        exit 1
    fi
done
# The configuration needs absolute paths: the CGI program runs in the directory of the script.
TESTER=$(cd "$(dirname "$TESTER")" && pwd)/$(basename "$TESTER")
CGI_TESTER=$(cd "$(dirname "$CGI_TESTER")" && pwd)/$(basename "$CGI_TESTER")

if ! make > /dev/null; then
    echo "make FAILED"
    exit 1
fi

SITE=$(mktemp -d)
mkdir -p "$SITE/www" "$SITE/uploads" "$SITE/YoupiBanane/nop" "$SITE/YoupiBanane/Yeah"
echo "<h1>webserv</h1>" > "$SITE/www/index.html"
echo "youpi" > "$SITE/YoupiBanane/youpi.bad_extension"
echo "youpi" > "$SITE/YoupiBanane/youpi.bla"
echo "nop" > "$SITE/YoupiBanane/nop/youpi.bad_extension"
echo "pouic" > "$SITE/YoupiBanane/nop/other.pouic"
echo "not happy" > "$SITE/YoupiBanane/Yeah/not_happy.bad_extension"

# What the tester asks for:
#  - / answers GET only;
#  - /post_body answers POST with a body of at most 100 bytes;
#  - /directory is YoupiBanane, and a directory shows its youpi.bad_extension;
#  - a file that ends with .bla answers POST by running cgi_tester.
cat > "$SITE/tester.conf" << EOF
server {
    listen 127.0.0.1:$PORT;
    root $SITE/www;

    location / {
        allow_methods GET;
    }

    location /post_body {
        allow_methods POST;
        client_max_body_size 100;
        upload_store $SITE/uploads;
    }

    location /directory {
        alias $SITE/YoupiBanane;
        index youpi.bad_extension;
        allow_methods GET POST;
        client_max_body_size 0;
        cgi .bla $CGI_TESTER;
    }
}
EOF

LD_PRELOAD="${WEBSERV_PRELOAD:-}" ./webserv "$SITE/tester.conf" > "$SITE/server.log" 2>&1 &
SERVER=$!

stop_server() {
    kill -INT "$SERVER" 2> /dev/null
    wait "$SERVER" 2> /dev/null
    SERVER_STATUS=$?
}
trap 'stop_server; rm -rf "$SITE"' EXIT

# Wait until the port answers; a server that could not start has exited by then.
for attempt in $(seq 50); do
    if (exec 3<> "/dev/tcp/127.0.0.1/$PORT") 2> /dev/null; then
        break
    fi
    if ! kill -0 "$SERVER" 2> /dev/null; then
        echo "the server did not start:"
        cat "$SITE/server.log"
        exit 1
    fi
    sleep 0.1
done

# The tester waits for "enter" five times before it starts.
yes "" | head -n 20 | "$TESTER" "http://127.0.0.1:$PORT" 2>&1 | tee "$SITE/tester.log"
TESTER_STATUS=${PIPESTATUS[2]}

echo
failed=0
if [ "$TESTER_STATUS" -ne 0 ] || grep -q "FATAL" "$SITE/tester.log"; then
    echo "FAIL  the tester stopped (exit status $TESTER_STATUS)"
    failed=1
else
    echo "OK    the tester finished all its tests"
fi
if kill -0 "$SERVER" 2> /dev/null; then
    echo "OK    the server is still running"
else
    echo "FAIL  the server is not running any more"
    failed=1
fi
if grep -qE '" 5[0-9][0-9] ' "$SITE/server.log"; then
    echo "FAIL  the server answered with a 5xx:"
    grep -E '" 5[0-9][0-9] ' "$SITE/server.log" | head -5
    failed=1
else
    echo "OK    no answer was a 5xx"
fi
stop_server
if [ "$SERVER_STATUS" -eq 0 ]; then
    echo "OK    the server stopped with status 0"
else
    echo "FAIL  the server stopped with status $SERVER_STATUS"
    failed=1
fi
trap - EXIT
rm -rf "$SITE"

echo
if [ "$failed" -eq 0 ]; then echo "== the 42 tester passed"; else echo "== the 42 tester FAILED"; fi
exit "$failed"
