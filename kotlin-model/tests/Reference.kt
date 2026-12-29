import java.math.BigDecimal

/**
 * A second exchange, for tests only. It shares no code with the real one and
 * works differently on purpose: it trades one share at a time and its auction
 * tries every single cent from lo to hi. All limits must be in that range.
 * Reasons for rejections are left out. To reach huge orders one share at a time,
 * a "share" in here can stand for a block of `unit` real shares.
 */
class Reference(private val lo: Long, private val hi: Long, private val unit: Long = 1) {
    private class Rest(val id: Long, val limit: Long, var left: Long)

    private val bids = mutableListOf<Rest>()
    private val asks = mutableListOf<Rest>()
    private var trading = false
    private var orders = 0L
    private var last = -1L
    private var lines = 0

    private var out = mutableListOf<String>()

    // shares traded so far between one pair, printed when the pair changes
    private var pairBuy = 0L
    private var pairSell = 0L
    private var pairPrice = 0L
    private var pairShares = 0L

    fun line(text: String): List<String> {
        out = mutableListOf()
        lines++
        val body = text.trim(' ', '\t')
        if (body == "" || body[0] == '#') return out
        val order = ORDER.matchEntire(body)
        val cancel = CANCEL.matchEntire(body)
        if (order != null) {
            val (side, shares, price, type) = order.destructured
            val n = BigDecimal(shares)
            val cents = BigDecimal(price).movePointRight(2)
            if (n < BigDecimal.ONE || n > BILLION || cents < BigDecimal.ONE || cents > BILLION) {
                reject()
            } else {
                check(n.toLong() % unit == 0L)
                arrive(side == "BUY", n.toLong() / unit, cents.longValueExact(), type == "IMMEDIATE")
            }
        } else if (cancel != null) {
            val id = BigDecimal(cancel.groupValues[1])
            val found = (bids + asks).firstOrNull { BigDecimal(it.id) == id.stripTrailingZeros().setScale(0) }
            if (found == null) reject() else {
                out += "CANCELLED ${found.id} ${found.left * unit}"
                bids.remove(found)
                asks.remove(found)
            }
        } else if (body == "OPEN" && !trading) {
            auction()
            trading = true
        } else if (body == "CLOSE" && trading) {
            trading = false
        } else {
            reject()
        }
        return out
    }

    private fun reject() { out += "REJECTED line $lines" }

    private fun arrive(buying: Boolean, shares: Long, limit: Long, immediate: Boolean) {
        val me = Rest(++orders, limit, shares)
        out += "ACCEPTED ${me.id}"
        while (trading && me.left > 0) {
            if (buying) {
                val ask = cheapest() ?: break
                if (ask.limit > limit) break
                oneShare(me, ask, ask.limit)
            } else {
                val bid = dearest() ?: break
                if (bid.limit < limit) break
                oneShare(bid, me, bid.limit)
            }
        }
        flushPair()
        if (me.left == 0L) return
        if (immediate) out += "CANCELLED ${me.id} ${me.left * unit}"
        else if (buying) bids += me
        else asks += me
    }

    private fun auction() {
        var prices = (lo..hi).toList()
        val demand = LongArray(prices.size) { i -> bids.sumOf { if (it.limit >= lo + i) it.left else 0L } }
        val supply = LongArray(prices.size) { i -> asks.sumOf { if (it.limit <= lo + i) it.left else 0L } }
        fun traded(p: Long) = minOf(demand[(p - lo).toInt()], supply[(p - lo).toInt()])
        fun gap(p: Long) = maxOf(demand[(p - lo).toInt()], supply[(p - lo).toInt()]) - traded(p)

        val most = prices.maxOf(::traded)
        if (most == 0L) return
        prices = prices.filter { traded(it) == most }
        val smallest = prices.minOf(::gap)
        prices = prices.filter { gap(it) == smallest }
        if (last > 0) {
            val nearest = prices.minOf { maxOf(it, last) - minOf(it, last) }
            prices = prices.filter { it == last - nearest || it == last + nearest }
        }
        val price = prices.first()
        out += "AUCTION ${most * unit} @ ${money(price)}"
        repeat(Math.toIntExact(most)) { oneShare(dearest()!!, cheapest()!!, price) }
        flushPair()
    }

    // Lists are in order of arrival, so a strict comparison keeps the earliest.
    private fun cheapest(): Rest? {
        var best: Rest? = null
        for (a in asks) if (best == null || a.limit < best.limit) best = a
        return best
    }

    private fun dearest(): Rest? {
        var best: Rest? = null
        for (b in bids) if (best == null || b.limit > best.limit) best = b
        return best
    }

    private fun oneShare(buy: Rest, sell: Rest, price: Long) {
        if (buy.id != pairBuy || sell.id != pairSell) flushPair()
        pairBuy = buy.id
        pairSell = sell.id
        pairPrice = price
        pairShares++
        last = price
        if (--buy.left == 0L) bids.remove(buy)
        if (--sell.left == 0L) asks.remove(sell)
    }

    private fun flushPair() {
        if (pairShares > 0) out += "TRADE buy $pairBuy sell $pairSell ${pairShares * unit} @ ${money(pairPrice)}"
        pairShares = 0
        pairBuy = 0
        pairSell = 0
    }

    private fun money(cents: Long) = BigDecimal.valueOf(cents, 2).toPlainString()

    private companion object {
        val ORDER = Regex("""(BUY|SELL)[ \t]+([0-9]+)[ \t]+([0-9]+(?:\.[0-9]{1,2})?)(?:[ \t]+(NORMAL|IMMEDIATE))?""")
        val CANCEL = Regex("""CANCEL[ \t]+([0-9]+)""")
        val BILLION = BigDecimal(1_000_000_000)
    }
}
