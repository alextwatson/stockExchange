# stockExchange

A mock stock exchange written in K&R C.

    make        # build
    make run    # build and run tests/basic.txt, or add FILE=orders.txt
    make test   # check the output for every file in tests/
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

## Matching

- The best price trades first. Orders at the same price trade in arrival order.
- A trade happens at the price of the order that was already waiting.
- Unfilled shares of a normal order keep waiting, in the same place in line.
- New orders are rejected while the market is closed. Cancelling always works.
- Waiting orders stay in the book when the market closes.

## Style

- K&R (pre-ANSI) function definitions: parameter types are declared between
  the parameter list and the body.
- Function declarations have no prototypes (`int add();`), so the compiler does
  not check argument counts or types at call sites.
- Compiled as C89: `/* */` comments, and variables declared at the top of a block.
