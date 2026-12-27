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

run: $(BIN)
	./$(BIN)

clean:
	rm -rf build

.PHONY: all run clean
