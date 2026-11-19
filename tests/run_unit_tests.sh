#!/bin/bash
# Builds and runs the unit test programs (tests/unit/*_test.cpp), one line per program.
#
#   tests/run_unit_tests.sh                 all of them
#   tests/run_unit_tests.sh client router   only client_test and router_test
#   CXX=clang++ tests/run_unit_tests.sh     with another compiler
#
# The exit status is 0 only when every program printed OK.
cd "$(dirname "$0")/.." || exit 1

CXX=${CXX:-c++}
FLAGS="-Wall -Wextra -Werror -std=c++98 -I srcs -I tests/unit"
OUT=obj/tests

if ! make -s CXX="$CXX" > /dev/null; then
    echo "make FAILED"
    exit 1
fi

# The objects of the server without its main(): every test program brings its own.
OBJECTS=$(for source in srcs/*/*.cpp; do
              object=obj/${source#srcs/}
              echo "${object%.cpp}.o"
          done)
mkdir -p "$OUT"

if [ $# -gt 0 ]; then
    TESTS=$(for name in "$@"; do echo "tests/unit/${name%_test}_test.cpp"; done)
else
    TESTS=$(ls tests/unit/*_test.cpp)
fi

# Build all of them at once, run them one after the other: some listen on a fixed port.
for test in $TESTS; do
    name=$(basename "$test" .cpp)
    $CXX $FLAGS "$test" $OBJECTS -o "$OUT/$name" 2> "$OUT/$name.build.log" &
done
wait

failures=0
total=0
for test in $TESTS; do
    name=$(basename "$test" .cpp)
    total=$((total + 1))
    if [ -s "$OUT/$name.build.log" ] || [ ! -x "$OUT/$name" ]; then
        echo "$name: BUILD FAILED"
        head -5 "$OUT/$name.build.log"
        failures=$((failures + 1))
        continue
    fi
    output=$("./$OUT/$name" 2>&1 | tail -5)
    if [ "$(echo "$output" | tail -1)" = "OK" ]; then
        echo "$name: OK"
    else
        echo "$name: FAILED"
        echo "$output"
        failures=$((failures + 1))
    fi
done
echo "== $((total - failures))/$total OK"
[ "$failures" -eq 0 ]
