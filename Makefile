CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11

all: vixen

vixen: vixen.c
	$(CC) $(CFLAGS) -o vixen vixen.c -lm

test: vixen
	./tests/run.sh

clean:
	rm -f vixen

.PHONY: all test clean
