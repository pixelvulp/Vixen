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

echo "== fox hints =="
./vixen -e 'let name = 1
print(nmae)' 2>&1 | grep -q "did you mean 'name'"
./vixen -e 'let l = [1, 2]
print(l[2])' 2>&1 | grep -q "last item is l\[-1\]"
./vixen -e 'lets x = 1' 2>&1 | grep -q "did you mean the keyword 'let'"
./vixen -e 'print(1/0)' 2>&1 | grep -q "foxes never divide by zero"
./vixen -e 'print("a{print $1}b")' | grep -q "a{print \$1}b"
./vixen -e 'print("hi {40+2}")' | grep -q "hi 42"
./vixen -e 'let p = run("seq 1 5") | run("tail -1") | int()
assert(p == 5)'

echo "== self-hosted (vixen.vix) =="
./vixen vixen.vix tests/all.vix
./vixen vixen.vix examples/fizzbuzz.vix | head -3
./vixen vixen.vix -e 'print("self-hosted", 40 + 2)' 2>/dev/null || true
out=$(./vixen vixen.vix vixen.vix -e 'print("two layers", 40 + 2)' 2>/dev/null || true)
[ "$out" = "two layers 42" ]

echo "== all checks passed =="
