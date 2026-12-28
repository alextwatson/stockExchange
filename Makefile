CC = cc
# K&R function definitions are intentional, so silence only that warning.
CFLAGS = -std=c89 -g -Wall -Wno-deprecated-non-prototype

BIN = build/stockExchange
SRC = $(wildcard src/*.c)
OBJ = $(SRC:src/%.c=build/%.o)
HDR = $(wildcard src/*.h)

all: $(BIN)

$(BIN): $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ)

build/%.o: src/%.c $(HDR) Makefile
	@mkdir -p build
	$(CC) $(CFLAGS) -c -o $@ $<

# usage: make run FILE=orders.txt
FILE = tests/basic.txt
run: $(BIN)
	./$(BIN) $(FILE)

build/gen: tools/gen.c build/book.o src/book.h Makefile
	$(CC) $(CFLAGS) -Isrc -o $@ tools/gen.c build/book.o

# usage: make random COUNT=10000 SEED=1 OUT=random.txt
COUNT = 10000
SEED = 1
OUT = random.txt
random: build/gen
	./build/gen $(COUNT) $(SEED) > $(OUT)

# each tests/x.txt must produce exactly tests/x.out
test: $(BIN)
	@for t in tests/*.txt; do \
		./$(BIN) $$t | diff $${t%.txt}.out - || exit 1; \
		echo "ok $$t"; \
	done

clean:
	rm -rf build

.PHONY: all run random test clean
