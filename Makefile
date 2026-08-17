CC ?= cc
CFLAGS ?= -O2 -g
WARNINGS := -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes

.PHONY: all clean test asan

all: lispy

lispy: lispy.c
	$(CC) -std=c17 $(CFLAGS) $(WARNINGS) $< -o $@

test: lispy
	./test.sh

asan: CFLAGS := -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
asan: clean lispy
	ASAN_OPTIONS=detect_leaks=1 ./test.sh

clean:
	rm -f lispy
