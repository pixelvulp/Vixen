CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11

all: vixen

vixen: vixen.c
	$(CC) $(CFLAGS) -o vixen vixen.c -lm

test: vixen
	./tests/run.sh

selfhost: vixen
	./vixen vixen.vix tests/all.vix
	@echo "self-hosted: all tests passed"

clean:
	rm -f vixen

.PHONY: all test selfhost clean
