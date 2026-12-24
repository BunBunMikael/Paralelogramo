CC ?= cc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Werror
CPPFLAGS += -I../source

.PHONY: all test clean
all: test_core

test_core: test_core.c ../source/rom.c ../source/machine.c ../source/cpu.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

test: test_core
	./test_core

clean:
	rm -f test_core
