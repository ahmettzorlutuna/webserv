#!/bin/bash
# The stress test of the evaluation: siege in benchmark mode on an empty page, several rounds
# on the same server without a restart. Afterwards the server must be as it was: availability
# of at least 99.5 %, memory that does not keep growing, no connection and no child left.
#
#   tests/tools/run_siege.sh                 three rounds: 25 clients for 60 s twice, then 255 for 30 s
#   SECONDS_PER_ROUND=10 tests/tools/run_siege.sh      a quick version
#   PORT=9090 tests/tools/run_siege.sh
cd "$(dirname "$0")/../.." || exit 1

if ! command -v siege > /dev/null 2>&1; then
    echo "siege is not installed"
    exit 2
fi
if ! make > /dev/null; then
    echo "make FAILED"
    exit 1
fi

PORT=${PORT:-8080}
LONG=${SECONDS_PER_ROUND:-60}
SITE=$(mktemp -d)
mkdir -p "$SITE/www"
: > "$SITE/www/empty.html"
echo "<h1>webserv</h1>" > "$SITE/www/index.html"
cat > "$SITE/siege.conf" << EOF_CONFIG
server {
    listen 127.0.0.1:$PORT;
    root $SITE/www;
}
EOF_CONFIG

# The access log would be a million lines per minute: only the error log is kept. siege
# itself counts every answer that is not a success.
./webserv "$SITE/siege.conf" > /dev/null 2> "$SITE/error.log" &
SERVER=$!
trap 'kill -INT "$SERVER" 2> /dev/null; wait "$SERVER" 2> /dev/null; rm -rf "$SITE"' EXIT
for attempt in $(seq 50); do
    (exec 3<> "/dev/tcp/127.0.0.1/$PORT") 2> /dev/null && break
    kill -0 "$SERVER" 2> /dev/null || { echo "the server did not start:"; cat "$SITE/error.log"; exit 1; }
    sleep 0.1
done

memory() { awk '/VmRSS/ {print $2}' "/proc/$SERVER/status" 2> /dev/null; }
open_fds() { ls "/proc/$SERVER/fd" 2> /dev/null | wc -l; }

failed=0
idle_fds=$(open_fds)
echo "idle: $(memory) kB, $idle_fds open fds"
last_memory=0
round() {       # round <clients> <seconds>
    siege -b -c "$1" -t "${2}S" "http://127.0.0.1:$PORT/empty.html" > "$SITE/siege.log" 2>&1
    availability=$(grep -E "^Availability:|\"availability\"" "$SITE/siege.log" | grep -oE "[0-9]+\.[0-9]+" | head -1)
    transactions=$(grep -E "^Transactions:|\"transactions\"" "$SITE/siege.log" | grep -oE "[0-9]+" | head -1)
    failures=$(grep -E "^Failed transactions:|\"failed_transactions\"" "$SITE/siege.log" | grep -oE "[0-9]+" | head -1)
    successes=$(grep -E "^Successful transactions:|\"successful_transactions\"" "$SITE/siege.log" | grep -oE "[0-9]+" | head -1)
    sleep 1
    now=$(memory)
    echo "$1 clients, $2 s: availability ${availability:-?} %, ${transactions:-?} transactions, ${failures:-?} failed; afterwards $now kB, $(open_fds) open fds"
    if [ -z "$availability" ] || ! awk "BEGIN { exit !($availability >= 99.5) }"; then
        echo "FAIL  availability is below 99.5 %"
        tail -15 "$SITE/siege.log"
        failed=1
    fi
    # siege calls a 404 "available" too: the answers themselves have to be successes. (Its two
    # counters may differ by the one request that was on its way when the time was up.)
    if ! awk "BEGIN { exit !(${successes:-0} >= ${transactions:-1} * 0.995) }"; then
        echo "FAIL  only ${successes:-0} of ${transactions:-?} answers were a success (is the page there?)"
        failed=1
    fi
    if ! kill -0 "$SERVER" 2> /dev/null; then
        echo "FAIL  the server is not running any more"
        failed=1
    fi
    last_memory=$now
}

round 25 "$LONG"
first_memory=$last_memory
round 25 "$LONG"
round 255 $((LONG / 2))

sleep 2
echo "at the end: $(memory) kB, $(open_fds) open fds, $(ps -o pid= --ppid "$SERVER" 2> /dev/null | wc -l) children"
# The first round fills the allocator; after it the memory has to stay where it is.
if [ -n "$first_memory" ] && [ "$(memory)" -gt $((first_memory + 20000)) ]; then
    echo "FAIL  memory grew from $first_memory kB after the first round to $(memory) kB"
    failed=1
fi
if [ "$(open_fds)" -ne "$idle_fds" ]; then
    echo "FAIL  $(open_fds) descriptors are open, $idle_fds were when idle: a connection is hanging"
    failed=1
fi
children=$(ps -o pid= --ppid "$SERVER" 2> /dev/null | wc -l)
if [ "$children" -ne 0 ]; then
    echo "FAIL  the server has $children child process(es)"
    failed=1
fi
errors=$(grep -c "\[error\]" "$SITE/error.log")
if [ "$errors" -ne 0 ]; then
    echo "FAIL  the error log has $errors line(s):"
    grep "\[error\]" "$SITE/error.log" | head -5
    failed=1
fi

echo
if [ "$failed" -eq 0 ]; then echo "== the server holds up under siege"; else echo "== the siege test FAILED"; fi
exit "$failed"
