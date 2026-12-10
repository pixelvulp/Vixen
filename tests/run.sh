#!/bin/sh
# Build Vixen and run the test suite plus smoke checks.
set -eu
cd "$(dirname "$0")/.."

sh tools/mkrom.sh vixen.vix stdlib.vix vixen_vix.h
cc -O2 -Wall -Wextra -std=c11 -DVIXEN_VIX_EMBEDDED -o vixen vixen.c -lm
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
./vixen --native -e 'let l = [1, 2]
print(l[2])' 2>&1 | grep -q "last item is l\[-1\]"
./vixen -e 'lets x = 1' 2>&1 | grep -q "did you mean the keyword 'let'"
./vixen -e 'print(1/0)' 2>&1 | grep -q "foxes never divide by zero"
./vixen -e 'print("a{print $1}b")' | grep -q "a{print \$1}b"
./vixen -e 'let r = run("sh -c \"sleep 1 &\"")
assert(r.code == 0)' 2>&1 | grep -q "still holds its output pipe"
./vixen -e 'print("hi {40+2}")' | grep -q "hi 42"
./vixen -e 'let p = run("seq 1 5") | run("tail -1") | int()
assert(p == 5)'

echo "== boot =="
./vixen --lex tests/all.vix | head -1 | grep -q '"t"'
out=$(./vixen --native -e 'print("native", 40 + 2)')
[ "$out" = "native 42" ]

echo "== self-hosted (vixen.vix) =="
./vixen tests/all.vix
./vixen examples/fizzbuzz.vix | head -3
out=$(./vixen -e 'print("self-hosted", 40 + 2)')
[ "$out" = "self-hosted 42" ]
out=$(./vixen vixen.vix -e 'print("two layers", 40 + 2)')
[ "$out" = "two layers 42" ]

echo "== forge (standalone binary from pure Vixen) =="
./vixen forge.vix /tmp/vix-forged "forged by vixen"
out=$(/tmp/vix-forged)
[ "$out" = "forged by vixen" ]
rm -f /tmp/vix-forged

echo "== all checks passed =="
