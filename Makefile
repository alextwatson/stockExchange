CC = cc
# K&R function definitions are intentional, so silence only that warning.
CFLAGS = -std=c89 -g -O2 -Wall -Wno-deprecated-non-prototype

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

# usage: make run FILE=orders.txt LOG=orders.log
FILE = tests/basic.txt
LOG =
run: $(BIN)
	./$(BIN) $(FILE) $(LOG)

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
	@sh tests/live.sh $(BIN)
	@for n in 1 3 100; do \
		sh tests/recover.sh $(BIN) $$n || exit 1; \
	done

clean:
	rm -rf build

.PHONY: all run random test clean
