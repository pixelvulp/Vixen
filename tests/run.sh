#!/bin/sh
# Build Vixen and run the test suite plus smoke checks.
set -eu
cd "$(dirname "$0")/.."

sh tools/mkrom.sh vixen.vix stdlib.vix vixen_vix.h
cc -O2 -Wall -Wextra -std=c11 -DVIXEN_VIX_EMBEDDED -o vixen vixen.c -lm
echo "== unit tests =="
./vixen tests/all.vix

echo "== package manager =="
./vixen tests/vulpix.vix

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

code=0
./vixen -e 'print(int(1e19))' >/dev/null 2>&1 || code=$?
[ "$code" -eq 1 ] || { echo "int() overflow should be an error"; exit 1; }

code=0
./vixen -e 'print(floor(1e300))' >/dev/null 2>&1 || code=$?
[ "$code" -eq 1 ] || { echo "floor() out of range should be an error"; exit 1; }

out=$(./vixen --native -e 'print([3, 1, 2].sort())')
[ "$out" = "[1, 2, 3]" ] || { echo "native method dispatch failed: $out"; exit 1; }

out=$(./vixen --native -e 'print("a,b".split(","))')
[ "$out" = "[\"a\", \"b\"]" ] || { echo "native string method failed: $out"; exit 1; }

./vixen examples/fizzbuzz.vix | head -3
./vixen examples/hello.vix Foxy

echo "== shell mode =="
out=$(printf '1 + 2\n' | ./vixen | grep -F 'vix> = 3')
[ -n "$out" ]

out=$(printf 'let x = 41\nx + 1\n' | ./vixen | grep -F 'vix> = 42')
[ -n "$out" ]

out=$(printf 'echo shell-fox\n' | ./vixen | grep -F 'vix> shell-fox')
[ -n "$out" ]

out=$(printf 'ls tests/ada.vix | head -1\n' | ./vixen | grep -F 'vix> tests/ada.vix')
[ -n "$out" ]

out=$(printf 'cd /\npwd\nexit\n' | ./vixen | grep -F 'vix> /')
[ -n "$out" ]

out=$(printf 'export VIX_TEST_FOX=17\nprint(env("VIX_TEST_FOX"))\n' | ./vixen | grep -F 'vix> 17')
[ -n "$out" ]

out=$(printf 'VIX_TEST_FOX=18\nprint(env("VIX_TEST_FOX"))\n' | ./vixen | grep -F 'vix> 18')
[ -n "$out" ]

out=$(printf 'cd ~\npwd\nexit\n' | ./vixen | grep -F "vix> $HOME")
[ -n "$out" ]

printf 'definitely-not-a-command-fox\n' | ./vixen 2>&1 | grep -q "not in \$PATH"

out=$(printf 'grep foxzy /dev/null\n' | ./vixen 2>&1 | grep -c 'exit 1')
[ "$out" -ge 1 ] || { echo "expected exit status line"; exit 1; }

code=0
printf 'exit 3\n' | ./vixen >/dev/null 2>&1 || code=$?
[ "$code" -eq 3 ] || { echo "shell exit code check failed"; exit 1; }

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

echo "== ada (the Archivist's compiler) =="
./vixen --native tests/ada.vix

echo "== compiled (compile.vix -> native x86-64) =="
for t in arith fib collatz logic strings lists loops maps io regress shadow; do
    ./vixen compile.vix tests/compiled/$t.vix /tmp/vix-comp-$t >/dev/null
    /tmp/vix-comp-$t > /tmp/vix-comp-out
    diff /tmp/vix-comp-out tests/compiled/$t.expected >/dev/null || {
        echo "compiled test failed: $t"; exit 1; }
done
./vixen compile.vix tests/compiled/exit.vix /tmp/vix-comp-exit >/dev/null
code=0
/tmp/vix-comp-exit > /dev/null || code=$?
[ "$code" -eq 3 ] || { echo "compiled exit code check failed"; exit 1; }
./vixen --native compile.vix tests/compiled/fib.vix /tmp/vix-comp-nfib >/dev/null
/tmp/vix-comp-nfib > /tmp/vix-comp-out
diff /tmp/vix-comp-out tests/compiled/fib.expected >/dev/null || {
    echo "native-engine compile failed"; exit 1; }
rm -f /tmp/vix-comp-arith /tmp/vix-comp-fib /tmp/vix-comp-collatz \
      /tmp/vix-comp-logic /tmp/vix-comp-exit /tmp/vix-comp-nfib \
      /tmp/vix-comp-strings /tmp/vix-comp-lists /tmp/vix-comp-loops \
      /tmp/vix-comp-maps /tmp/vix-comp-shadow \
      /tmp/vix-comp-io /tmp/vix-comp-regress \
      /tmp/vix-comp-out

echo "== bootstrap (compile.vix compiles itself, cc1 compiles a program) =="
./vixen --native compile.vix compile.vix ./cc1-boot >/dev/null
./cc1-boot tests/compiled/fib.vix ./cc1-boot-fib >/dev/null
./cc1-boot-fib > /tmp/vix-cc1-out
diff /tmp/vix-cc1-out tests/compiled/fib.expected >/dev/null || {
    echo "bootstrap self-compile failed"; exit 1; }

echo "== selfhost (cc1 compiles vixen.vix: the interpreter itself in pure Vixen) =="
./cc1-boot vixen.vix ./vixen-selfhost >/dev/null
./vixen-selfhost tests/compiled/selfhost.vix > /tmp/vix-sh-out
diff /tmp/vix-sh-out tests/compiled/selfhost.expected >/dev/null || {
    echo "selfhost interpreter failed"; exit 1; }
./vixen-selfhost compile.vix tests/compiled/fib.vix ./vix-sh-fib >/dev/null
./vix-sh-fib > /tmp/vix-sh-out
diff /tmp/vix-sh-out tests/compiled/fib.expected >/dev/null || {
    echo "selfhost compile chain failed"; exit 1; }
./cc1-boot compile.vix ./cc2-boot >/dev/null
cmp -s ./cc1-boot ./cc2-boot || {
    echo "self-compile fixed point differs"; exit 1; }
rm -f ./cc1-boot ./cc2-boot ./cc1-boot-fib ./vixen-selfhost ./vix-sh-fib \
      /tmp/vix-cc1-out /tmp/vix-sh-out

echo "== all checks passed =="
