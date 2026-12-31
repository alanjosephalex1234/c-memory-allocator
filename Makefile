CC = gcc
CPPFLAGS = -D_DEFAULT_SOURCE -Iinclude
CFLAGS = -std=c17 -Wall -Wextra -Werror -Wpedantic -Wconversion -Wshadow -O1 -g

.PHONY: all test clean san

san:
	$(CC) $(CPPFLAGS) $(CFLAGS) -fsanitize=address,undefined,leak -fno-omit-frame-pointer src/allocator.c tests/test_allocator.c -o test_allocator_san
	./test_allocator_san

all: test_allocator

test_allocator: src/allocator.c tests/test_allocator.c include/allocator.h
	$(CC) $(CPPFLAGS) $(CFLAGS) src/allocator.c tests/test_allocator.c -o test_allocator

test: test_allocator
	./test_allocator

clean:
	rm -f test_allocator test_allocator_san