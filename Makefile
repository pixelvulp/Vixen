# Ada — the Archivist of Better Yesterdays
#
#   make         build ./ada, the native Ada compiler
#   make test    run the full suite (unit, parser, seal, refusals, e2e)
#   make examples compile and run every example
#   make clean   remove build artifacts
#
# Bootstrap: the one and only cc step builds the vendored Vixen interpreter;
# everything after that is Vixen compiling Ada (via the kernel engine — the
# ROM engine's arena is too small to compile ada.vix in one piece). When ./ada
# can compile ada.vix herself (see the roadmap in README.md), the interpreter retires.

VIXEN_SRC = vendor/vixen/vixen.c
VIXEN_ROM = vixen_vix.h

all: ada

$(VIXEN_ROM): vendor/vixen/vixen.vix vendor/vixen/stdlib.vix
	sh vendor/vixen/tools/mkrom.sh vendor/vixen/vixen.vix vendor/vixen/stdlib.vix $(VIXEN_ROM)

vixen: $(VIXEN_SRC) $(VIXEN_ROM)
	cc -O2 -Wall -Wextra -std=c11 -I. -DVIXEN_VIX_EMBEDDED -o vixen $(VIXEN_SRC) -lm

ada: vixen ada.vix
	./vixen --native vendor/vixen/compile.vix ada.vix ada

test: ada
	./vixen --native tests/ada.vix
	@echo "ada: make test passed"

examples: ada
	mkdir -p build
	./ada examples/hello.ada build/hello
	./build/hello | grep -q "hello from ada"
	./ada examples/fib.ada build/fib
	[ "$$(./build/fib)" = "6765" ]
	./ada examples/ledger.ada build/ledger
	./build/ledger | grep -q "ledger total: 6"
	@echo "ada: examples compiled and ran"

clean:
	rm -f vixen ada $(VIXEN_ROM)
	rm -rf build tests/.ada_tmp

.PHONY: all test examples clean
