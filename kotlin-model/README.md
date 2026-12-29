# Stock exchange model in Kotlin

A one-stock exchange in Kotlin. It is written to be correct and easy to check, not fast.

    brew install kotlin
    ./build.sh
    ./exchange commands.txt      # or: ./exchange < commands.txt
    ./test.sh ../random.txt      # all tests, plus any files named

## Input

    BUY shares price [NORMAL|IMMEDIATE]
    SELL shares price [NORMAL|IMMEDIATE]
    CANCEL id
    OPEN
    CLOSE

Commands are case-sensitive. Prices are dollars with up to two decimals: `10`, `10.5`, `10.50`.
Blank lines and lines starting with `#` are skipped, but still count in line numbers.

## Output

    ACCEPTED id
    AUCTION shares @ price
    TRADE buy id sell id shares @ price
    CANCELLED id shares
    REJECTED line n: reason

`OPEN` prints nothing if no auction trade is possible. `CLOSE` prints nothing.

## Where the rules are silent

- An immediate order sent while the market is closed uses up an ID. A rejected command doesn't.
- Cancelling an unknown, filled or already cancelled order is rejected. So is `OPEN` when open and `CLOSE` when closed.
- The auction can pick any whole cent, including prices nobody entered.
- The last trade can be an auction trade or from an earlier session. Before the first trade, that tie-break is skipped.

## Tests

- `Hand.kt`: cases worked out by hand from the rules.
- `Reference.kt`: a second exchange that trades one share at a time and tries every cent in the auction.
  It must match the real one on every short sequence of commands, and on random ones.
- `Checker.kt`: checks each line of output against the rules, with its own record of every order.
