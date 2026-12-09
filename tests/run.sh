#!/bin/sh
# Build Vixen and run the test suite plus smoke checks.
set -eu
cd "$(dirname "$0")/.."

cc -O2 -Wall -Wextra -std=c11 -o vixen vixen.c -lm
echo "== unit tests =="
./vixen tests/all.vix

echo "== smoke checks =="
out=$(./vixen -e 'print("fox", 1 + 2)')
[ "$out" = "fox 3" ]

./vixen -e 'exit(3)' && { echo "exit code check failed"; exit 1; } || true
code=0
./vixen -e 'exit(3)' || code=$?
[ "$code" -eq 3 ]

./vixen -e 'let x = missing' >/dev/null 2>&1 && { echo "error check failed"; exit 1; } || true
code=0
./vixen -e 'let x = missing' >/dev/null 2>&1 || code=$?
[ "$code" -eq 1 ]

./vixen examples/fizzbuzz.vix | head -3
./vixen examples/hello.vix Foxy

echo "== all checks passed =="
