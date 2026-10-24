CC = gcc
CPPFLAGS = -D_POSIX_C_SOURCE=200809L
# GCC 13 calls the C23 dialect c2x; modern compilers accept c23.
CSTD := $(shell printf '' | $(CC) -std=c23 -x c -E - >/dev/null 2>&1 && echo c23 || echo c2x)
CFLAGS = -std=$(CSTD) -Wall -Wextra -Wpedantic -O2
SRC = $(wildcard src/*.c)
.PHONY: all debug clean test test-pty check
all: mysh
mysh: $(SRC) $(wildcard src/*.h)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SRC) $(LDFLAGS) -o $@
debug:
	$(MAKE) clean
	$(MAKE) CFLAGS='-std=$(CSTD) -Wall -Wextra -Wpedantic -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie' LDFLAGS='-fsanitize=address,undefined -no-pie'
test: all
	python3 tests/test_shell.py ./mysh
test-pty: all
	python3 tests/test_pty.py ./mysh
check:
	python3 tests/validate.py
clean:
	rm -f mysh
