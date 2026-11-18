#!/bin/bash
# Runs every automatic check of the repository, one after the other (about three minutes):
#   1. the unit tests (tests/unit, C++);
#   2. the end-to-end tests, which start the real ./webserv (tests/e2e, Python 3.8 or newer),
#      with every I/O call of the server traced and checked against the rule of the subject:
#      a socket or a pipe is only read or written after poll() reported it, once per round;
#   3. the rules of the subject that can be read from the sources and from the binary;
#   4. the proof that the checks of 2 and 3 work: servers and sources that break a rule on
#      purpose are caught;
#   5. the memory of the server running out at every allocation of every kind of request:
#      it must never die and always recover.
# The exit status is 0 only when all of them pass.
#
#   tests/run_all.sh
cd "$(dirname "$0")/.." || exit 1

failed=""
run() {
    local name=$1
    shift
    echo "=== $name"
    if ! "$@"; then
        failed="$failed, $name"
    fi
    echo
}

run "unit tests" tests/run_unit_tests.sh
run "end-to-end tests, traced" tests/tools/run_io_audit.sh
run "rules of the subject" tests/tools/check_rules.sh
run "the I/O check catches broken servers" tests/tools/run_io_audit.sh canaries
run "the rule check catches broken sources" tests/tools/check_rules.sh canaries
run "out of memory at every allocation" tests/tools/run_oom_sweep.sh

if [ -z "$failed" ]; then
    echo "== every check passed"
else
    echo "== FAILED: ${failed#, }"
    exit 1
fi
