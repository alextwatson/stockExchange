# stockExchange

[![tests](https://github.com/alextwatson/stockExchange/actions/workflows/tests.yml/badge.svg)](https://github.com/alextwatson/stockExchange/actions/workflows/tests.yml)

A mock stock exchange, written twice: a fast engine in K&R C, and a model of it
in Kotlin that checks it.

- **C** (`src/`): the exchange itself, with an event log, crash recovery and a
  load test. The rest of this file is about it.
- **Kotlin** (`kotlin-model/`): a separate engine for the same rules, written to
  be correct and easy to check, not fast. Its tests include cases worked out by
  hand, a rule checker and a second, simpler exchange to compare against. See
  [its README](kotlin-model/README.md).

Running the same commands through both engines found a real bug in the C one: a
zero byte in the input made it silently skip the next line. `make compare` runs
that check.

To build and run the C engine:

    make        # build
    make run    # build and run tests/basic.txt, or add FILE=orders.txt
                # and LOG=orders.log
    make test   # check the output for every file in tests/
    make crash  # kill the exchange 100 times and check that it recovers
    make compare # check the C engine against the Kotlin one (needs Kotlin)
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
seed always give the same commands. The generator is `tools/gen.c`.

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
on the output. It holds whatever commands have already arrived, up to 1000. A
command on its own is saved at once: it never waits for others to join it. A
number after the log's name changes the limit, and 1 saves every command
separately: `stockExchange orders.txt orders.log 1`.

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

## Performance

Measured on an Apple M4 with 16 GB of memory. The exchange uses one thread. The
commands are random ones from `tools/gen.c`: mostly orders, about 10% cancels
and 1% mistakes. All of them came through a file or a pipe, not a network.

| Reading commands from a file              | Result                 |
|-------------------------------------------|------------------------|
| No log, 5 million commands                | 2.2 million commands/s |
| With a log, 1 million commands            | 143,000 commands/s     |
| Recovering 1 million commands from a log  | 0.85 s                 |

The 5 million commands made 3.2 million trades and left 163,000 orders waiting.
With a log, forcing data onto the disk is what limits the speed.

### Grouping orders by price

At first, a new order that had to wait found its place by walking past every
order at the same or a better price. The longer the list, the slower that got.
Now a tree of the waiting prices leads straight to the right place. These are
the times just before and just after that one change, without a log:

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
replies came:

| Commands/s          | 50%    | 99%      | 99.9%    |
|---------------------|--------|----------|----------|
| 1,000,000, no log   | 8 us   | 35 us    | 2 ms     |
| 1,000, with a log   | 5.9 ms | 8 ms     | 10 ms    |
| 100,000, with a log | 7.5 ms | 12-17 ms | 19-34 ms |

At 200,000 commands/s with a log, the exchange can't keep up, and replies fall
further and further behind.

Change the load with `make load RATE=50000 COUNT=500000 SEED=2 BATCH=100`.
BATCH is the most commands saved at once. A low limit costs speed: at 100, the
exchange already struggles with 20,000 commands/s.

## Style

- K&R (pre-ANSI) function definitions: parameter types are declared between
  the parameter list and the body.
- Function declarations have no prototypes (`int add();`), so the compiler does
  not check argument counts or types at call sites.
- Compiled as C89: `/* */` comments, and variables declared at the top of a block.
