#!/bin/bash
# Runs every automatic check of the repository, one after the other:
#   1. the unit tests (tests/unit, C++);
#   2. the end-to-end tests, which start the real ./webserv (tests/e2e, Python 3.8 or newer);
#   3. the audit of the rules of the subject (tests/tools/check_rules.sh).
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
run "end-to-end tests" python3 -m unittest discover -s tests/e2e
run "rules of the subject" tests/tools/check_rules.sh

if [ -z "$failed" ]; then
    echo "== every check passed"
else
    echo "== FAILED: ${failed#, }"
    exit 1
fi
