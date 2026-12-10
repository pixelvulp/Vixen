CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11
LDFLAGS ?=
PREFIX ?= $(HOME)/.local

all: vixen

vixen: vixen.c vixen.vix stdlib.vix tools/mkrom.sh
	tools/mkrom.sh vixen.vix stdlib.vix vixen_vix.h
	$(CC) $(CFLAGS) $(LDFLAGS) -DVIXEN_VIX_EMBEDDED -o vixen vixen.c -lm

install: vixen
	install -Dm755 vixen $(PREFIX)/bin/vixen

test: vixen
	./tests/run.sh

selfhost: vixen
	./vixen tests/all.vix
	./vixen vixen.vix -e 'print("two layers", 40 + 2)'
	@echo "self-hosted: all tests passed"

clean:
	rm -f vixen vixen_vix.h

.PHONY: all install test selfhost clean
