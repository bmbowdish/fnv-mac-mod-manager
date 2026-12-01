# fnv-lodgen: distant LOD generator for the Fallout: New Vegas Mac port.
#   make            build ./fnv-lodgen (macOS: Xcode command line tools; Linux: any C99 compiler and zlib)
#   make test       build and run the tests on synthetic data (Python 3)
#   make clean
CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=c99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare
LDLIBS  += -lz -lm
SRC      = $(wildcard src/*.c)
OBJ      = $(SRC:src/%.c=build/%.o)

fnv-lodgen: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDLIBS)

build/%.o: src/%.c src/*.h
	@mkdir -p build
	$(CC) $(CFLAGS) -c -o $@ $<

test: fnv-lodgen
	python3 tests/run_tests.py ./fnv-lodgen

clean:
	rm -rf build fnv-lodgen

.PHONY: test clean
