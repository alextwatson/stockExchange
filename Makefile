CXX = c++
WARN = -Wall -Wextra -Wconversion -Wshadow
CXXFLAGS = -std=c++17 -g -O2 $(WARN) -fstack-protector-strong

# The same with checks for wrong memory, overflow and other undefined behavior,
# which end the program at the first. Slow, so only for tests.
CHECKS = -std=c++17 -g -O1 $(WARN) -fsanitize=address,undefined \
	-fno-sanitize-recover=all -fno-omit-frame-pointer -D_GLIBCXX_ASSERTIONS

# only tools/load.c, whose K&R function definitions are intentional
CC = cc
CFLAGS = -std=c89 -g -O2 -Wall -Wno-deprecated-non-prototype

BIN = build/stockExchange
SRC = $(wildcard src/*.cpp)
OBJ = $(SRC:src/%.cpp=build/%.o)
HDR = $(wildcard src/*.hpp)

all: $(BIN)

$(BIN): $(OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJ)

build/%.o: src/%.cpp $(HDR) Makefile
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -c -o $@ $<

CHECKED = build/checked/stockExchange
$(CHECKED): $(SRC) $(HDR) Makefile
	@mkdir -p build/checked
	$(CXX) $(CHECKS) -o $@ $(SRC)

build/checked/book_test: tests/book_test.cpp src/book.cpp $(HDR) Makefile
	@mkdir -p build/checked
	$(CXX) $(CHECKS) -o $@ tests/book_test.cpp src/book.cpp

PARTS = src/line.cpp src/log.cpp src/out.cpp
build/checked/parts_test: tests/parts_test.cpp $(PARTS) $(HDR) Makefile
	@mkdir -p build/checked
	$(CXX) $(CHECKS) -o $@ tests/parts_test.cpp $(PARTS)

# usage: make run FILE=orders.txt LOG=orders.log
FILE = tests/basic.txt
LOG =
run: $(BIN)
	./$(BIN) $(FILE) $(LOG)

build/gen: tools/gen.cpp build/book.o src/book.hpp Makefile
	$(CXX) $(CXXFLAGS) -Isrc -o $@ tools/gen.cpp build/book.o

# usage: make random COUNT=10000 SEED=1 OUT=random.txt
COUNT = 10000
SEED = 1
OUT = random.txt
random: build/gen
	./build/gen $(COUNT) $(SEED) > $(OUT)

build/load: tools/load.c Makefile
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tools/load.c

# usage: make load RATE=100000 COUNT=1000000 SEED=1 BATCH=50000
# sends random commands live, RATE a second, without a log and then with one
RATE = 100000
BATCH = 50000
load: COUNT = 1000000
load: $(BIN) build/gen build/load
	./build/gen $(COUNT) $(SEED) > build/load.txt
	@rm -f build/load.log
	./build/load $(BIN) build/load.txt $(RATE)
	./build/load $(BIN) build/load.txt $(RATE) build/load.log $(BATCH)

# each tests/x.txt must produce exactly tests/x.out, also with the checks
test: $(BIN) $(CHECKED) build/checked/book_test build/checked/parts_test
	@./build/checked/book_test
	@./build/checked/parts_test build/parts_test.tmp 2> build/parts_test.err
	@for t in tests/*.txt; do \
		./$(BIN) $$t | diff $${t%.txt}.out - || exit 1; \
		./$(CHECKED) $$t | diff $${t%.txt}.out - || exit 1; \
		echo "ok $$t"; \
	done
	@sh tests/live.sh $(CHECKED)
	@sh tests/recover.sh $(CHECKED) 3
	@sh tests/live.sh $(BIN)
	@sh tests/batch.sh $(BIN)
	@for n in 1 3 100; do \
		sh tests/recover.sh $(BIN) $$n || exit 1; \
	done

MODEL = kotlin-model/build/exchange.jar
$(MODEL): $(wildcard kotlin-model/src/*.kt)
	sh kotlin-model/build.sh

# usage: make compare COUNT=50000 SEED=1
# needs Kotlin; checks the C++ engine against the model in kotlin-model
compare: COUNT = 50000
compare: $(BIN) build/gen $(MODEL)
	@sh tests/compare.sh $(BIN) build/gen $(COUNT) $(SEED)

# usage: make crash COUNT=1000000 SEED=1 KILLS=100
KILLS = 100
crash: COUNT = 1000000
crash: $(BIN) build/gen
	@sh tests/crash.sh $(BIN) build/gen $(COUNT) $(SEED) $(KILLS)

clean:
	rm -rf build

.PHONY: all run random load test compare crash clean
