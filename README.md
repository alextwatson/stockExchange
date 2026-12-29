# stockExchange

A mock stock exchange written in K&R C.

    make        # build
    make run    # build and run tests/basic.txt, or add FILE=orders.txt
                # and LOG=orders.log
    make test   # check the output for every file in tests/
    make random # write random commands to random.txt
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
on the output. It holds whatever commands have already arrived, up to 100. A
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

## Style

- K&R (pre-ANSI) function definitions: parameter types are declared between
  the parameter list and the body.
- Function declarations have no prototypes (`int add();`), so the compiler does
  not check argument counts or types at call sites.
- Compiled as C89: `/* */` comments, and variables declared at the top of a block.
