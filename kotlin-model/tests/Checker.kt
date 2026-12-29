/**
 * Checks the printed output line by line against the rules, without working
 * out what the output should be. It keeps its own record of every order.
 */
class Checker {
    private class Rec(val id: Long, val buy: Boolean, val limit: Long, val immediate: Boolean, var left: Long)

    private val live = linkedMapOf<Long, Rec>()
    private var open = false
    private var ids = 0L

    fun after(input: String, output: List<String>) {
        val words = input.trim().split(Regex("[ \t]+"))
        if (output.any { it.startsWith("REJECTED") }) {
            must(output.size == 1, "a rejected line did something")
            return
        }
        when (words[0]) {
            "BUY", "SELL" -> order(words, output)
            "CANCEL" -> {
                must(output.size == 1, "cancel prints one line")
                val rec = live.remove(words[1].toLong())
                must(rec != null && output[0] == "CANCELLED ${rec.id} ${rec.left}", "cancel is wrong")
            }
            "OPEN" -> {
                must(!open, "opened twice")
                if (output.isNotEmpty()) auction(output)
                open = true
            }
            "CLOSE" -> { must(open && output.isEmpty(), "close is wrong"); open = false }
            else -> must(output.isEmpty() && (words[0] == "" || words[0][0] == '#'), "bad line accepted")
        }
        if (open) {
            val bid = live.values.filter { it.buy }.maxOfOrNull { it.limit } ?: 0
            val ask = live.values.filter { !it.buy }.minOfOrNull { it.limit } ?: Long.MAX_VALUE
            must(bid < ask, "waiting orders could still trade")
        }
    }

    private fun order(words: List<String>, output: List<String>) {
        val price = words[2].toBigDecimal().movePointRight(2).longValueExact()
        val me = Rec(++ids, words[0] == "BUY", price, words.getOrNull(3) == "IMMEDIATE", words[1].toLong())
        must(output[0] == "ACCEPTED ${me.id}", "wrong ID")
        val cancelled = output.last().startsWith("CANCELLED")
        for (t in output.subList(1, output.size - if (cancelled) 1 else 0)) {
            must(open, "traded while closed")
            val (buy, sell, qty, at) = trade(t)
            val other = live[if (me.buy) sell else buy]
            must(other != null && me.id == (if (me.buy) buy else sell), "traded the wrong orders")
            must(at == other.limit, "waiting order must set the price")
            must(if (me.buy) at <= me.limit else at >= me.limit, "outside the limit")
            fill(me, other, qty)
        }
        if (cancelled) must(me.immediate && me.left > 0 && output.last() == "CANCELLED ${me.id} ${me.left}", "bad leftover")
        else if (me.left > 0) { must(!me.immediate, "immediate order left waiting"); live[me.id] = me }
    }

    private fun auction(output: List<String>) {
        val (total, price) = Regex("""AUCTION (\d+) @ (\d+\.\d\d)""").matchEntire(output[0])!!.destructured
        var sum = 0L
        for (t in output.drop(1)) {
            val (buy, sell, qty, at) = trade(t)
            val b = live[buy]
            val s = live[sell]
            must(b != null && s != null && b.buy && !s.buy, "traded the wrong orders")
            must(at == price.replace(".", "").toLong(), "auction has one price")
            must(b.limit >= at && s.limit <= at, "outside the limit")
            first(b)
            fill(b, s, qty)
            sum += qty
        }
        must(sum == total.toLong() && sum > 0, "auction total is wrong")
    }

    private fun fill(a: Rec, resting: Rec, qty: Long) {
        first(resting)
        must(qty > 0 && qty == minOf(a.left, resting.left), "wrong number of shares")
        for (r in listOf(a, resting)) {
            r.left -= qty
            if (r.left == 0L) live.remove(r.id)
        }
    }

    /** No order on the same side has a better price, or the same price and an earlier ID. */
    private fun first(r: Rec) = must(
        live.values.none {
            val better = if (r.buy) it.limit > r.limit else it.limit < r.limit
            it.buy == r.buy && (better || (it.limit == r.limit && it.id < r.id))
        },
        "someone else was ahead in line",
    )

    private data class T(val buy: Long, val sell: Long, val qty: Long, val at: Long)

    private fun trade(line: String): T {
        val m = Regex("""TRADE buy (\d+) sell (\d+) (\d+) @ (\d+)\.(\d\d)""").matchEntire(line) ?: error("not a trade: $line")
        val (b, s, q, d, c) = m.destructured
        return T(b.toLong(), s.toLong(), q.toLong(), (d + c).toLong())
    }
}

@OptIn(kotlin.contracts.ExperimentalContracts::class)
fun must(ok: Boolean, message: String) {
    kotlin.contracts.contract { returns() implies ok }
    if (!ok) throw AssertionError(message)
}
