private var cases = 0

/** Worked out by hand from the rules. `>` starts an input line; the rest is expected output. */
private fun case(name: String, script: String) {
    cases++
    val lines = script.trimIndent().lines()
    val input = lines.filter { it.startsWith(">") }.joinToString("") { it.drop(1).removePrefix(" ") + "\n" }
    val want = lines.filter { !it.startsWith(">") }.joinToString("") { it + "\n" }
    val got = engine(input)
    must(got == want, "$name\nexpected:\n$want\ngot:\n$got")
}

private fun rejected(line: String, reason: String) {
    cases++
    for (state in listOf("", "OPEN\n")) {
        val n = if (state == "") 1 else 2
        val got = engine("$state$line\nBUY 1 1\n")
        must(got == "REJECTED line $n: $reason\nACCEPTED 1\n", "'$line' gave:\n$got")
    }
}

private fun raw(name: String, input: String, want: String) {
    cases++
    val got = engine(input)
    must(got == want, "$name gave:\n$got")
}

fun hand(): String {
    // ---- open trading ----
    case("waiting order sets the price, buyer arriving", """
        > OPEN
        > SELL 100 10.00
        ACCEPTED 1
        > BUY 100 10.50
        ACCEPTED 2
        TRADE buy 2 sell 1 100 @ 10.00
    """)
    case("waiting order sets the price, seller arriving", """
        > OPEN
        > BUY 100 10.50
        ACCEPTED 1
        > SELL 100 10.00
        ACCEPTED 2
        TRADE buy 1 sell 2 100 @ 10.50
    """)
    case("equal limits trade, one cent apart does not", """
        > OPEN
        > SELL 5 10.01
        ACCEPTED 1
        > BUY 5 10.00
        ACCEPTED 2
        > BUY 5 10.01
        ACCEPTED 3
        TRADE buy 3 sell 1 5 @ 10.01
    """)
    case("best price first, then first come", """
        > OPEN
        > SELL 10 10.02
        ACCEPTED 1
        > SELL 10 10.01
        ACCEPTED 2
        > SELL 10 10.01
        ACCEPTED 3
        > BUY 25 10.02
        ACCEPTED 4
        TRADE buy 4 sell 2 10 @ 10.01
        TRADE buy 4 sell 3 10 @ 10.01
        TRADE buy 4 sell 1 5 @ 10.02
        > CANCEL 1
        CANCELLED 1 5
    """)
    case("best buyer first", """
        > OPEN
        > BUY 1 9.98
        ACCEPTED 1
        > BUY 1 9.99
        ACCEPTED 2
        > SELL 3 9.00
        ACCEPTED 3
        TRADE buy 2 sell 3 1 @ 9.99
        TRADE buy 1 sell 3 1 @ 9.98
        > CANCEL 3
        CANCELLED 3 1
    """)
    case("a partly filled order keeps its place", """
        > OPEN
        > BUY 10 5
        ACCEPTED 1
        > BUY 10 5
        ACCEPTED 2
        > SELL 4 5
        ACCEPTED 3
        TRADE buy 1 sell 3 4 @ 5.00
        > SELL 8 5
        ACCEPTED 4
        TRADE buy 1 sell 4 6 @ 5.00
        TRADE buy 2 sell 4 2 @ 5.00
    """)
    case("immediate leftovers are cancelled", """
        > OPEN
        > SELL 10 5
        ACCEPTED 1
        > BUY 15 5 IMMEDIATE
        ACCEPTED 2
        TRADE buy 2 sell 1 10 @ 5.00
        CANCELLED 2 5
        > SELL 1 5 IMMEDIATE
        ACCEPTED 3
        CANCELLED 3 1
        > BUY 1 5
        ACCEPTED 4
        > SELL 1 5 IMMEDIATE
        ACCEPTED 5
        TRADE buy 4 sell 5 1 @ 5.00
        > CANCEL 2
        REJECTED line 7: order has no waiting shares
    """)

    // ---- closed ----
    case("starts closed, collects, and cancels immediate orders in full", """
        > CLOSE
        REJECTED line 1: market is already closed
        > SELL 5 1
        ACCEPTED 1
        > BUY 5 2 IMMEDIATE
        ACCEPTED 2
        CANCELLED 2 5
        > BUY 5 2 NORMAL
        ACCEPTED 3
        > CANCEL 1
        CANCELLED 1 5
        > OPEN
        > OPEN
        REJECTED line 7: market is already open
    """)
    case("no closing auction; orders and IDs carry to the next session", """
        > OPEN
        > BUY 5 10
        ACCEPTED 1
        > CLOSE
        > SELL 3 9
        ACCEPTED 2
        > OPEN
        AUCTION 3 @ 9.00
        TRADE buy 1 sell 2 3 @ 9.00
        > CLOSE
        > CANCEL 1
        CANCELLED 1 2
        > BUY 1 1
        ACCEPTED 3
    """)

    // ---- auction ----
    case("price that trades the most shares", """
        > BUY 100 10.05
        ACCEPTED 1
        > BUY 100 10.02
        ACCEPTED 2
        > SELL 150 10.01
        ACCEPTED 3
        > SELL 100 10.04
        ACCEPTED 4
        > OPEN
        AUCTION 150 @ 10.01
        TRADE buy 1 sell 3 100 @ 10.01
        TRADE buy 2 sell 3 50 @ 10.01
        > CANCEL 2
        CANCELLED 2 50
    """)
    // $0.91 to $1.00 trades 10 with a gap of 10; $1.01 to $1.05 trades 10 with no gap.
    case("smallest gap can win at a price nobody entered", """
        > BUY 10 1.05
        ACCEPTED 1
        > BUY 10 1.00
        ACCEPTED 2
        > SELL 10 0.90
        ACCEPTED 3
        > OPEN
        AUCTION 10 @ 1.01
        TRADE buy 1 sell 3 10 @ 1.01
    """)
    case("no last trade: lowest price", """
        > BUY 10 1.05
        ACCEPTED 1
        > SELL 10 1.00
        ACCEPTED 2
        > OPEN
        AUCTION 10 @ 1.00
        TRADE buy 1 sell 2 10 @ 1.00
    """)
    for ((last, price) in listOf("1.03" to "1.03", "0.50" to "1.00", "9.00" to "1.05")) {
        case("closest to the last trade, $last", """
            > OPEN
            > BUY 1 $last
            ACCEPTED 1
            > SELL 1 $last
            ACCEPTED 2
            TRADE buy 1 sell 2 1 @ $last
            > CLOSE
            > BUY 10 1.05
            ACCEPTED 3
            > SELL 10 1.00
            ACCEPTED 4
            > OPEN
            AUCTION 10 @ $price
            TRADE buy 3 sell 4 10 @ $price
        """)
    }
    case("the auction price becomes the last trade", """
        > BUY 1 2.00
        ACCEPTED 1
        > SELL 1 2.00
        ACCEPTED 2
        > OPEN
        AUCTION 1 @ 2.00
        TRADE buy 1 sell 2 1 @ 2.00
        > CLOSE
        > BUY 1 3.00
        ACCEPTED 3
        > SELL 1 1.00
        ACCEPTED 4
        > OPEN
        AUCTION 1 @ 2.00
        TRADE buy 3 sell 4 1 @ 2.00
    """)
    // $1.00: demand 2, supply 1. $1.01: demand 1, supply 1. The gap decides before the distance.
    case("gap beats closeness to the last trade", """
        > OPEN
        > BUY 1 1.00
        ACCEPTED 1
        > SELL 1 1.00
        ACCEPTED 2
        TRADE buy 1 sell 2 1 @ 1.00
        > CLOSE
        > BUY 1 1.10
        ACCEPTED 3
        > BUY 1 1.00
        ACCEPTED 4
        > SELL 1 0.90
        ACCEPTED 5
        > OPEN
        AUCTION 1 @ 1.01
        TRADE buy 3 sell 5 1 @ 1.01
    """)
    // $1.01: demand 3, supply 2. $1.02: demand 2, supply 2+1=3. Both trade 2 with a gap of 1.
    for ((last, price) in listOf("1.00" to "1.01", "1.05" to "1.02")) {
        case("equal gaps on opposite sides, last $last", """
            > OPEN
            > BUY 1 $last
            ACCEPTED 1
            > SELL 1 $last
            ACCEPTED 2
            TRADE buy 1 sell 2 1 @ $last
            > CLOSE
            > BUY 2 1.02
            ACCEPTED 3
            > BUY 1 1.01
            ACCEPTED 4
            > SELL 2 1.01
            ACCEPTED 5
            > SELL 1 1.02
            ACCEPTED 6
            > OPEN
            AUCTION 2 @ $price
            TRADE buy 3 sell 5 2 @ $price
        """)
    }
    case("auction order: price, then earliest", """
        > BUY 5 10.00
        ACCEPTED 1
        > BUY 5 10.01
        ACCEPTED 2
        > BUY 5 10.01
        ACCEPTED 3
        > SELL 4 9.99
        ACCEPTED 4
        > SELL 4 9.98
        ACCEPTED 5
        > SELL 4 9.98
        ACCEPTED 6
        > OPEN
        AUCTION 12 @ 9.99
        TRADE buy 2 sell 5 4 @ 9.99
        TRADE buy 2 sell 6 1 @ 9.99
        TRADE buy 3 sell 6 3 @ 9.99
        TRADE buy 3 sell 4 2 @ 9.99
        TRADE buy 1 sell 4 2 @ 9.99
        > SELL 9 10.00
        ACCEPTED 7
        TRADE buy 1 sell 7 3 @ 10.00
    """)
    case("nothing can trade: no auction", """
        > BUY 5 9
        ACCEPTED 1
        > SELL 5 10
        ACCEPTED 2
        > OPEN
        > BUY 5 10
        ACCEPTED 3
        TRADE buy 3 sell 2 5 @ 10.00
    """)

    // ---- limits ----
    case("largest and smallest orders", """
        > BUY 1000000000 10000000.00
        ACCEPTED 1
        > BUY 1000000000 10000000
        ACCEPTED 2
        > SELL 1000000000 0.01
        ACCEPTED 3
        > SELL 1 10000000.0
        ACCEPTED 4
        > OPEN
        AUCTION 1000000001 @ 10000000.00
        TRADE buy 1 sell 3 1000000000 @ 10000000.00
        TRADE buy 2 sell 4 1 @ 10000000.00
        > CANCEL 2
        CANCELLED 2 999999999
    """)

    // ---- cancelling and mistakes ----
    case("cancel only what is waiting; rejections use no ID and change nothing", """
        > CANCEL 1
        REJECTED line 1: no such order
        > BUY 5 1
        ACCEPTED 1
        > CANCEL 0
        REJECTED line 3: no such order
        > CANCEL 2
        REJECTED line 4: no such order
        > CANCEL 99999999999999999999999999
        REJECTED line 5: no such order
        > BUY 0 1
        REJECTED line 6: shares must be from 1 to 1000000000
        > CANCEL 01
        CANCELLED 1 5
        > CANCEL 1
        REJECTED line 8: order has no waiting shares
        > SELL 5 1
        ACCEPTED 2
    """)
    case("filled orders can't be cancelled", """
        > OPEN
        > BUY 5 1
        ACCEPTED 1
        > SELL 5 1
        ACCEPTED 2
        TRADE buy 1 sell 2 5 @ 1.00
        > CANCEL 1
        REJECTED line 4: order has no waiting shares
        > CANCEL 2
        REJECTED line 5: order has no waiting shares
    """)

    val price = "price must be dollars with at most two decimals"
    val range = "price must be from 0.01 to 10000000.00"
    for (p in listOf("99.999", ".50", "10.", ".", "$100.00", "-5.00", "+5", "1e3", "1,000", "1.2.3", "1..2", "abc", "٣", "0x10", "NaN"))
        rejected("BUY 100 $p", price)
    for (p in listOf("0", "0.0", "0.00", "10000000.01", "10000001", "99999999999999999999", "9223372036854775807", "184467440737095517"))
        rejected("SELL 100 $p", range)
    for (q in listOf("10.5", "-1", "+1", "1e3", "abc", "1,000", "٣")) rejected("BUY $q 1", "shares must be a whole number")
    for (q in listOf("0", "1000000001", "99999999999999999999")) rejected("SELL $q 1", "shares must be from 1 to 1000000000")
    rejected("BUY", "BUY needs a number of shares and a price")
    rejected("SELL 100", "SELL needs a number of shares and a price")
    rejected("BUY 100 1 LATER", "order type must be NORMAL or IMMEDIATE")
    rejected("BUY 100 1 normal", "order type must be NORMAL or IMMEDIATE")
    rejected("BUY 100 1 NORMAL 5", "too many words after BUY")
    rejected("CANCEL", "CANCEL needs exactly one order ID")
    rejected("CANCEL 1 2", "CANCEL needs exactly one order ID")
    for (id in listOf("abc", "-1", "1.0")) rejected("CANCEL $id", "order ID must be a whole number")
    rejected("OPEN 1", "OPEN takes nothing after it")
    rejected("CLOSE now", "CLOSE takes nothing after it")
    for (c in listOf("HOLD 1 1", "buy 1 1", "open", "BUY1 1", "\u00a0BUY 1 1", "é")) rejected(c, "unknown command")

    raw("blank lines and comments count", "\n# hi\n  \t\n  # BUY 1 1\nNO\n", "REJECTED line 5: unknown command\n")
    raw("spaces, tabs, Windows endings, no final newline", " BUY\t1   0.01 \r\nCANCEL 1", "ACCEPTED 1\nCANCELLED 1 1\n")
    raw("a lone carriage return does not end a line", "\rOPEN\nCLOSE\n", "REJECTED line 1: unknown command\nREJECTED line 2: market is already closed\n")
    raw("prices", "BUY 1 10\nBUY 1 10.5\nBUY 1 010.05\nOPEN\nSELL 3 1\n",
        "ACCEPTED 1\nACCEPTED 2\nACCEPTED 3\nACCEPTED 4\nTRADE buy 2 sell 4 1 @ 10.50\nTRADE buy 3 sell 4 1 @ 10.05\nTRADE buy 1 sell 4 1 @ 10.00\n")
    raw("empty file", "", "")
    return "$cases cases"
}
