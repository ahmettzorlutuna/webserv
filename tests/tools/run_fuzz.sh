#!/bin/bash
# Fuzzes the parsers of the server with libFuzzer, AddressSanitizer and UBSan: the request
# parser, the multipart reader, the reader of CGI output and the configuration parser.
# Needs clang++ with libFuzzer; that is a tool for the developer's machine, not for the build.
#
#   tests/tools/run_fuzz.sh            30 seconds for each target
#   tests/tools/run_fuzz.sh 300        five minutes for each target
#   tests/tools/run_fuzz.sh 60 request_parser      one target only
#
# A crash, a sanitizer report or a broken promise (see the targets in tests/fuzz) ends the
# target; the input that did it is kept in obj/fuzz/<target>/ and shown.
cd "$(dirname "$0")/../.." || exit 1

SECONDS_EACH=${1:-30}
ONLY=${2:-}
OUT=obj/fuzz
FLAGS="-std=c++98 -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -I srcs"

if ! echo 'extern "C" int LLVMFuzzerTestOneInput(const unsigned char*, unsigned long) { return 0; }' \
        | clang++ -x c++ -fsanitize=fuzzer - -o /dev/null 2> /dev/null; then
    echo "clang++ with libFuzzer is not installed"
    exit 2
fi

mkdir -p "$OUT/objects"
echo "--- building the sources with the sanitizers"
for source in srcs/*/*.cpp; do
    object="$OUT/objects/$(echo "${source#srcs/}" | tr '/' '_')"
    clang++ $FLAGS -c "$source" -o "${object%.cpp}.o" &
done
wait

# A few valid inputs for each target: the fuzzer starts from them.
seeds() {
    mkdir -p "$OUT/$1/corpus"
    case "$1" in
        request_parser)
            printf 'GET /a/b?x=1 HTTP/1.1\r\nHost: localhost\r\nUser-Agent: fuzz\r\n\r\n' > "$OUT/$1/corpus/get"
            printf 'POST /up HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhelloGET / HTTP/1.0\r\n\r\n' > "$OUT/$1/corpus/post"
            printf 'POST /c HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n5;x=y\r\nhello\r\n0\r\nT: 1\r\n\r\n' > "$OUT/$1/corpus/chunked"
            printf 'HEAD /%%2e%%2e/a%%20b/../c HTTP/1.1\r\nhost: A\r\nConnection: close, TE\r\n\r\n' > "$OUT/$1/corpus/head"
            printf 'DELETE //x/./y HTTP/1.1\nHost: a\nX: 1\nX: 2\n\n' > "$OUT/$1/corpus/lf" ;;
        multipart)
            printf 'multipart/form-data; boundary=XYZ\n--XYZ\r\nContent-Disposition: form-data; name="f"; filename="a.txt"\r\nContent-Type: text/plain\r\n\r\ndata\r\n--XYZ\r\nContent-Disposition: form-data; name="t"\r\n\r\nv\r\n--XYZ--\r\n' > "$OUT/$1/corpus/form"
            printf 'Multipart/Form-Data; charset=x; boundary="q q"\n--q q\r\nContent-Disposition: form-data; name=a\r\n\r\n\r\n--q q--' > "$OUT/$1/corpus/quoted" ;;
        cgi_response)
            printf 'Status: 404 Not Found\r\nContent-Type: text/plain\r\nSet-Cookie: a=1\r\nSet-Cookie: b=2\r\n\r\nbody' > "$OUT/$1/corpus/status"
            printf 'Location: /x\n\n' > "$OUT/$1/corpus/location"
            printf 'Content-Type: text/html\n\n<p>\n\n</p>' > "$OUT/$1/corpus/lf" ;;
        config)
            cp config/default.conf "$OUT/$1/corpus/default"
            cat config/bad/*.conf > "$OUT/$1/corpus/bad" ;;
    esac
}

failed=0
for target in request_parser multipart cgi_response config; do
    if [ -n "$ONLY" ] && [ "$ONLY" != "$target" ]; then
        continue
    fi
    echo "--- $target, $SECONDS_EACH seconds"
    seeds "$target"
    if ! clang++ $FLAGS "tests/fuzz/fuzz_$target.cpp" "$OUT"/objects/*.o -o "$OUT/$target/fuzz" 2> "$OUT/$target/build.log"; then
        echo "FAIL  $target does not build:"
        head -5 "$OUT/$target/build.log"
        failed=1
        continue
    fi
    (cd "$OUT/$target" && ./fuzz corpus -max_total_time="$SECONDS_EACH" -timeout=10 -rss_limit_mb=4096 \
        -max_len=20000 -print_final_stats=1 > run.log 2>&1)
    status=$?
    runs=$(grep -oE "stat::number_of_executed_units: [0-9]+" "$OUT/$target/run.log" | grep -oE "[0-9]+$")
    if [ "$status" -eq 0 ]; then
        echo "OK    ${runs:-?} inputs, nothing found"
    else
        echo "FAIL  after ${runs:-?} inputs (exit status $status):"
        grep -E "ERROR|SUMMARY|runtime error|depends on how|Test unit written" "$OUT/$target/run.log" | head -8
        for input in "$OUT/$target"/crash-* "$OUT/$target"/timeout-* "$OUT/$target"/oom-*; do
            [ -f "$input" ] && { echo "      the input ($input):"; head -c 400 "$input" | od -c | head -12; }
        done
        failed=1
    fi
done

echo
if [ "$failed" -eq 0 ]; then echo "== the fuzzers found nothing"; else echo "== the fuzzers FOUND something"; fi
exit "$failed"
