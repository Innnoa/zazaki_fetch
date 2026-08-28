#!/usr/bin/env bash
# Smoke test for zazaki_fetch: configure, build, run, and sanity-check the output.
set -euo pipefail

cd "$(dirname "$0")/.."

cmake -S . -B build
cmake --build build

# Run zazaki_fetch and keep the exit status (don't let set -e abort early).
set +e
output="$(./build/zazaki_fetch)"
status=$?
set -e

echo "$output"

if [[ $status -ne 0 ]]; then
    echo "FAIL: zazaki_fetch exited with status $status" >&2
    exit 1
fi

# uname -n is used instead of the `hostname` binary (not present on all
# minimal systems); both read the same kernel hostname.
if ! grep -qF "$(uname -n)" <<<"$output"; then
    echo "FAIL: output does not contain hostname ($(uname -n))" >&2
    exit 1
fi

echo "PASS"
