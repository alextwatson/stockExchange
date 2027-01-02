# stockExchange

[![tests](https://github.com/alextwatson/stockExchange/actions/workflows/tests.yml/badge.svg)](https://github.com/alextwatson/stockExchange/actions/workflows/tests.yml)

A mock stock exchange, written twice: a fast engine in C++, and a model of it
in Kotlin that checks it.

- **C++** (`src/`): the exchange itself, with an event log, crash recovery and a
  load test. The rest of this file is about it.
- **Kotlin** (`kotlin-model/`): a separate engine for the same rules, written to
  be correct and easy to check, not fast. Its tests include cases worked out by
  hand, a rule checker and a second, simpler exchange to compare against. See
  [its README](kotlin-model/README.md).

Running the same commands through both engines found a real bug in the fast one: a
zero byte in the input made it silently skip the next line. `make compare` runs
that check.

To build and run the C++ engine, with a compiler for C++17:

    make        # build
    make run    # build and run tests/basic.txt, or add FILE=orders.txt
                # and LOG=orders.log
    make test   # check the output for every file in tests/, and run its programs
    make crash  # kill the exchange 100 times and check that it recovers
    make compare # check the C++ engine against the Kotlin one (needs Kotlin)
    make random # write random commands to random.txt
    make load   # time the exchange under a steady load
    make clean  # remove build output

## Input

The exchange trades one stock and reads commands from a file, one per line:

    OPEN
    SELL 150 10.00
    BUY 200 10.00
    CANCEL 2
    CLOSE

`BUY` and `SELL` take a number of shares and a price limit: the most a
buyer will pay, or the least a seller will accept. `CANCEL` takes an order id.

An order can end with a type, `NORMAL` or `IMMEDIATE`, as in
`BUY 200 10.00 IMMEDIATE`. Without one it is normal. Both types trade with
whatever matches right away. Then a normal order's unfilled shares wait, and an
immediate order's are cancelled.

Blank lines and lines starting with `#` are skipped.

### Random input

`make random COUNT=50000 SEED=7 OUT=big.txt` writes a file of random orders,
cancels, sessions and deliberate mistakes. The settings default to 10000 lines,
seed 1 and `random.txt`, and an existing file is overwritten. The same count and
seed always give the same commands. The generator is `tools/gen.cpp`.

## Output

Each line of results starts with its number, counting up from 1:

    #1 auction: nothing matched
    #2 market open
    #3 order 1: sell 150 at 10.00
    #4 order 2: buy 200 at 10.00
    #5   trade: 150 at 10.00 (buy order 2, sell order 1)

Recovering from a crash can repeat results (see Event log), always with the
same numbers. So a receiver should remember the last number it saw, skip any
that are not higher, and ignore a line that was cut off.

At the end of the input comes a list of the orders still waiting. It is not
numbered, as it is a report and not the result of a command.

## Matching

- The best price trades first. Orders at the same price trade in arrival order.
- A trade happens at the price of the order that was already waiting.
- Unfilled shares of a normal order keep waiting, in the same place in line.
- Cancelling works whether the market is open or closed.

## Opening auction

The market starts closed. While it is closed, normal orders are collected
without trading, and immediate orders are cancelled. `OPEN` runs an auction on
the collected orders, all at one price, and then opens the market. Orders left
over from before the last `CLOSE` take part too.

For each price p:

- Demand D(p) is the shares wanted by buyers with a limit of p or higher.
- Supply S(p) is the shares offered by sellers with a limit of p or lower.
- The smaller of the two is how many shares can trade at p.

The price that trades the most shares wins. Ties go to the smallest gap between
D(p) and S(p), then the price closest to the last trade, then the lowest price.
The price can be one that no order named.

The highest-priced buyers and the lowest-priced sellers trade first, then the
earliest orders. Unfilled shares carry over into open trading at their own
limits. There is no closing auction.

## Event log

`stockExchange orders.txt orders.log` saves every command in `orders.log`, so
that nothing is lost in a crash. Without a log, nothing is saved.

Forcing data onto the disk is slow, so commands are saved in batches. A batch
is written to the log, forced onto the disk once, run, and only then confirmed
on the output. It holds whatever commands have already arrived, up to 50000 of
them or about 1 MB. A command on its own is saved at once: it never waits for
others to join it. A number after the log's name changes the limit of 50000, and
1 saves every command separately: `stockExchange orders.txt orders.log 1`.

To recover, run the same thing again. The exchange rebuilds the book by running
the saved commands, then carries on from the next line of the input.

- Results from before the crash are not printed again, except those of the last
  batch. The crash may have come before they were sent, so they can appear
  twice, with the same numbers.
- A batch cut short by the crash is dropped. None of it ran, so it is read from
  the input again.
- A log with any other damage, or one that does not match the start of the
  input, is refused. Adding lines to the end of the input is fine.
- Commands that were rejected are saved too. Blank lines and comments are not.
- Changing the matching rules changes what an old log rebuilds, so finish with
  a log before upgrading.

## Trading screen

`index.html` is a web page with the order book, the trades and the prices. Open
this project in [GoCoder](https://test.gocoder.io/app/), open `index.html` and
click Run.

- **Live** trades on the C++ engine in `src/`, compiled to WebAssembly: place and
  cancel orders, open and close the market, and start random traders.
  `web/engine.cpp` includes `src/main.cpp` as it is, and gives it commands from the
  page in place of a file. There is no log, so a new day starts empty.
- **Replay** plays back what a run of the engine printed, step by step.

- **Market feed** shows Bitcoin on [Bitstamp](https://www.bitstamp.net/), a real
  exchange, live, and checks the engine with it.

### Checked against a real exchange

Bitstamp sends every order and every trade, free and without a key. The Market
feed tab begins with the whole order book, then gives the engine each new
order and each cancellation. The engine matches them itself, and its trades are
compared with those that the exchange reports: the same buyer, seller, price and
amount. The tab counts how many agree. Each one that doesn't goes into the error
log, and the tab shows the latest. A click on it opens all that Bitstamp said about the two orders, what the engine did with
them, and what that shows, if anything. The page also gives those two orders, and
those that they traded with, to a second engine with an empty book. If the trade
differs there too, the cause is in what those few messages say, or leave out.
**Copy as a test** gives them as a test for `web/feed.test.ts`. All of it goes to the console too.

### Error log

`errors.log`, in the folder of the project, has every trade that differed: when it
was found, all that its tab shows, the orders that waited in the engine at that
price, the first in line first, and the test. Git leaves the file out.

A page cannot write files, so it sends each entry to its server, as `POST
/errors`, and `functions/errors.ts` adds it to the end of the file. A trade that
differs stays on the page, in red, until the server says that it is in the file.
Until then it is also kept in the browser's storage, so that it is still there
when the page opens again. If the storage is full, the page says how many entries
would be lost if it closed. An entry that was sent twice, as when the server
stopped before it answered, has the same id after its time.

Nothing is ever taken out of the file, and it has no largest size. To empty it,
delete it: the next entry makes a new one.

- Bitstamp has kinds of orders that the engine doesn't. A post-only order goes
  away if it would trade at once, and a fill-or-kill order goes away if it can't
  trade in full. `web/feed.ts` applies both rules, with what waits in the engine.
- A market order to buy can be for a sum of dollars, and then comes without an
  amount. The engine gets the amount of each of its trades, and finds the other
  side and the price. One to sell comes with its amount.
- Amounts are in 0.00000001 bitcoin. An order of more than 10 bitcoin goes to the
  engine in parts, as that is the most it takes at once.
- If the connection breaks, or a trade differs, it begins again with the whole
  book. The count goes on, and trades of the last moments that were not compared
  yet are counted apart.

`web/market.ts` rebuilds the book from the results alone. Its tests check that
it ends with the same waiting orders as the engine, for every file in `tests/`.
The page needs a GoCoder that can compile C++ for a page, with an import such
as `./engine.cpp?wasm`.

## Performance

The exchange uses one thread. The commands are random ones from `tools/gen.cpp`:
mostly orders, about 10% cancels and 1% mistakes. All of them came through a
file or a pipe, not a network.

The engine was written in C first, and every number below was measured with that
version. The one in C++ has the same design and prints the same results. In a web
page it takes some 10 to 15% longer. A part of that is its numbers, which have 64
bits there, where those of the C version had 32, and auctions of more than 2.1
billion shares were wrong. The rest is the checks under Safety. It has not been
timed outside a page yet.

These compare it with the version before results were written by hand, the log
was saved in one write a batch, and the tree of prices was replaced. Both ran
on the same Linux virtual machine, a 2.6 GHz Xeon with two cores. Its disk is
faster than most, so each wait for it was made 6 ms longer, much like a Mac's.

| Reading commands from a file              | Before     | After     | Speedup |
|-------------------------------------------|------------|-----------|---------|
| No log, 5 million commands                | 1.4 M/s    | 5.5 M/s   | 3.8x    |
| No log, 1 million orders at any price     | 0.4 M/s    | 1.5 M/s   | 3.6x    |
| No log, 1 million, half of them cancels   | 1.9 M/s    | 6.9 M/s   | 3.6x    |
| With a log, 1 million commands            | 0.10 M/s   | 2.4 M/s   | 23x     |
| Recovering 1 million commands from a log  | 1.7 s      | 0.4 s     | 4x      |

M/s is millions of commands a second. Results and logs are the same as before,
byte for byte. What made the difference:

- Results are written into one buffer by hand. `printf` took most of the time.
- A batch is one write to the log, not one for each command, and can hold
  50000 commands, not 1000. So each wait for the disk covers more of them.
- The log's checksum takes 8 bytes at a time, not one bit.
- The tree that leads to a price has the same 6 steps however many prices there
  are, and remembers where it was last. Orders come from blocks of memory that
  are used again, without a `malloc` for each.

The new tree uses more memory when orders are scattered over prices that are far
apart: up to about 500 bytes for each such price.

### On an Apple M4

The same two versions on an Apple M4, with nothing added to the waits for its
disk. Each time is the middle one of three runs:

| Reading commands from a file              | Before     | After     | Speedup |
|-------------------------------------------|------------|-----------|---------|
| No log, 5 million commands                | 2.3 M/s    | 14.1 M/s  | 6.1x    |
| With a log, 1 million commands            | 0.14 M/s   | 4.6 M/s   | 32x     |
| Recovering 1 million commands from a log  | 0.85 s     | 0.20 s    | 4.4x    |

### Grouping orders by price

At first, a new order that had to wait found its place by walking past every
order at the same or a better price. The longer the list, the slower that got.
Now a tree of the waiting prices leads straight to the right place. These are
the times just before and just after that one change, without a log, on an Apple
M4 with an earlier version:

| Commands                               | Before  | After   | Speedup |
|----------------------------------------|---------|---------|---------|
| 1 million random commands              | 3.75 s  | 0.36 s  | 10x     |
| 10,000 orders that all wait            | 0.082 s | 0.006 s | 14x     |
| 20,000 orders that all wait            | 0.481 s | 0.010 s | 47x     |
| 40,000 orders that all wait            | 1.932 s | 0.018 s | 109x    |
| 200,000 orders that all trade at once  | 0.058 s | 0.058 s | none    |

The orders that all wait have random prices. The gain grows with the number
waiting, and orders that trade at once gain nothing, as they never join the
list. The results are the same either way.

### Live load

`make load` sends commands live at a steady rate and times each reply. The time
runs from when a command was due to be sent, so if the exchange falls behind,
the wait counts. These are the times within which 50%, 99% and 99.9% of the
replies came, on the Linux machine above:

| Commands/s          | Before: 50% | 99%     | After: 50% | 99%    | 99.9%  |
|---------------------|-------------|---------|------------|--------|--------|
| 1,000,000, no log   | 4.8 ms      | 27 ms   | 21 us      | 4.8 ms | 6.7 ms |
| 3,000,000, no log   | falls behind|         | 2.5 ms     | 7.8 ms | 8.3 ms |
| 100,000, with a log | 15 ms       | 58 ms   | 10 ms      | 14 ms  | 16 ms  |
| 400,000, with a log | falls behind|         | 12 ms      | 16 ms  | 18 ms  |
| 800,000, with a log | falls behind|         | 15 ms      | 26 ms  | 27 ms  |

With a log, what a pipe can hold while the exchange waits for the disk is what
limits the speed.

On the Apple M4, also the middle of three runs:

| Commands/s          | Before: 50% | 99%     | After: 50% | 99%    | 99.9%  |
|---------------------|-------------|---------|------------|--------|--------|
| 1,000,000, no log   | 7 us        | 32 us   | 2 us       | 15 us  | 0.2 ms |
| 3,000,000, no log   | not run     |         | 5 us       | 71 us  | 0.8 ms |
| 1,000, with a log   | 5.9 ms      | 8.0 ms  | 5.9 ms     | 8.0 ms | 11 ms  |
| 100,000, with a log | 7.3 ms      | 9.9 ms  | 5.9 ms     | 8.0 ms | 13 ms  |
| 400,000, with a log | not run     |         | 5.6 ms     | 7.9 ms | 13 ms  |
| 800,000, with a log | not run     |         | 5.7 ms     | 9.6 ms | 14 ms  |

At 1,000 commands/s with a log nothing changed, as almost all of the time is one
wait for the disk.

Change the load with `make load RATE=50000 COUNT=500000 SEED=2 BATCH=100`.
BATCH is the most commands saved at once. A low limit costs speed: at 100, no
more than about 16,000 commands/s fit through a disk that takes 6 ms.

## Safety

Nothing that comes in may break the exchange: not a line of input, not a damaged
log, and not a mistake in the code that uses the order book.

- `Book` refuses shares and prices out of range, and any change from inside one
  of its callbacks. `submit` says what became of an order, and the compiler warns
  when nobody looks.
- Results are written through `Text`, which cannot write past its line. A line
  that would not fit counts as a failure, and is not sent.
- A log counts as new only if the file is shorter than its header. After saving
  has failed once, nothing more is saved, and so nothing more runs.
- The page can give the engine any number. It answers -1 to a wrong one.

`tests/book_test.cpp` gives many random orders to the book and to a slow and
simple one, compares every trade, and checks all links after each step.
`tests/parts_test.cpp` damages a log at every byte, and cuts it there: it must
give whole batches as they were, or be refused and left alone. Both run in
GoCoder too. `make test` builds the engine and both programs with the checks of
the compiler for memory, overflow and undefined behavior.

## How it got faster: an agentic loop

The faster engine came from a loop in which AI agents did the work and the
project's own checks decided whether it was good enough:

1. **Measure.** `make load` and timed runs showed where the time went: `printf`,
   a write to the log for every command, and a checksum that took one bit at a
   time.
2. **Change.** An agent rewrote those parts. The rule was that results and logs
   had to stay the same, byte for byte, so speed could not come from doing less.
3. **Check.** `make test` compares exact output, and `make crash` kills the
   exchange at random moments and checks that nothing confirmed was lost.
4. **Review.** A second agent, in a separate chat, reviewed the change. It
   compared the new engine with the old one on 250 random files and on 2 million
   commands, ran the address and undefined behavior checkers, and tried running
   out of memory. The change went in only after it approved.
5. **Measure again.** The old and new versions were timed side by side on the
   same machine, which gave the tables above.

What makes such a loop work is a check that an agent can run by itself and can't
argue with. This project had those before the speedup began: exact expected
outputs, a random command generator with fixed seeds, crash tests, and a second
engine in Kotlin to disagree with. That last one had already found a real bug.

## Style

- C++17, without exceptions: running out of memory is reported by what a function
  returns. `Buffer` and `Pool` are used where `std::vector` could only throw.
- What a class opens or allocates, it closes or frees by itself.
- Shares, prices and order ids have 64 bits everywhere.
- `tools/load.c`, which only sends commands, is still K&R C.
