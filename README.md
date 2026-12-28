# stockExchange

A mock stock exchange written in K&R C.

    make        # build
    make run    # build and run tests/basic.txt, or add FILE=orders.txt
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

## Style

- K&R (pre-ANSI) function definitions: parameter types are declared between
  the parameter list and the body.
- Function declarations have no prototypes (`int add();`), so the compiler does
  not check argument counts or types at call sites.
- Compiled as C89: `/* */` comments, and variables declared at the top of a block.
