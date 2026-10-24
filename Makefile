CC = gcc
CPPFLAGS = -D_POSIX_C_SOURCE=200809L
# GCC 13 calls the C23 dialect c2x; modern compilers accept c23.
CSTD := $(shell printf '' | $(CC) -std=c23 -x c -E - >/dev/null 2>&1 && echo c23 || echo c2x)
CFLAGS = -std=$(CSTD) -Wall -Wextra -Wpedantic -O2
SRC = $(wildcard src/*.c)
TEST_FLAGS = -std=$(CSTD) -Wall -Wextra -Wpedantic -O2
CLANG := $(shell command -v clang 2>/dev/null || command -v clang-18 2>/dev/null || echo clang)
.PHONY: all debug clean test test-pty test-repeat check
all: mysh
mysh: $(SRC) $(wildcard src/*.h)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SRC) $(LDFLAGS) -o $@
debug:
	$(MAKE) clean
	$(MAKE) CFLAGS='-std=$(CSTD) -Wall -Wextra -Wpedantic -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie' LDFLAGS='-fsanitize=address,undefined -no-pie'
tests/bin:
	mkdir -p $@
tests/bin/test-shell: tests/test_shell.c tests/test_common.c tests/test_common.h | tests/bin
	$(CC) $(CPPFLAGS) $(TEST_FLAGS) tests/test_shell.c tests/test_common.c -o $@
tests/bin/test-pty: tests/test_pty.c tests/test_common.c tests/test_common.h | tests/bin
	$(CC) $(CPPFLAGS) $(TEST_FLAGS) tests/test_pty.c tests/test_common.c -o $@
tests/bin/validate: tests/validate.c tests/test_common.c tests/test_common.h | tests/bin
	$(CC) $(CPPFLAGS) $(TEST_FLAGS) tests/validate.c tests/test_common.c -o $@
test: all tests/bin/test-shell
	./tests/bin/test-shell
test-pty: all tests/bin/test-pty
	./tests/bin/test-pty
test-repeat: all tests/bin/test-pty
	./tests/bin/test-pty 20
check: tests/bin/validate
	./tests/bin/validate $(CLANG)
clean:
	rm -f mysh tests/bin/test-shell tests/bin/test-pty tests/bin/validate
