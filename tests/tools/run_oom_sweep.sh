#!/bin/bash
# Builds the server with an operator new that can fail on request (tests/tools/oom_new.cpp)
# and runs the sweep: memory runs out at every allocation of every kind of request, and the
# server has to survive each time (tests/tools/oom_sweep.py). About two minutes.
#
#   tests/tools/run_oom_sweep.sh              every scenario
#   tests/tools/run_oom_sweep.sh script       only the scenarios with "script" in their name
cd "$(dirname "$0")/../.." || exit 1

CXX=${CXX:-c++}
if ! make -s CXX="$CXX" > /dev/null; then
    echo "make FAILED"
    exit 1
fi
OBJECTS=$(for source in srcs/*.cpp srcs/*/*.cpp; do
              object=obj/${source#srcs/}
              echo "${object%.cpp}.o"
          done)
mkdir -p obj/tests
if ! $CXX -Wall -Wextra -Werror -std=c++98 tests/tools/oom_new.cpp $OBJECTS -o obj/tests/webserv_oom; then
    echo "the server with the failing operator new does not build"
    exit 1
fi
WEBSERV_BIN="$PWD/obj/tests/webserv_oom" python3 tests/tools/oom_sweep.py "$@"
