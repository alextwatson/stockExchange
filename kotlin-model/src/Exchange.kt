/**
 * The exchange rules, written to be easy to check rather than fast: one plain
 * list of waiting orders, searched from end to end every time.
 */

sealed interface Event

data class Accepted(val id: Long) : Event

data class Trade(val buyId: Long, val sellId: Long, val qty: Long, val price: Long) : Event

data class Auction(val qty: Long, val price: Long) : Event

data class Cancelled(val id: Long, val qty: Long) : Event

data class Refused(val reason: String) : Event

class Exchange(private val emit: (Event) -> Unit) {
    private class Order(val id: Long, val side: Side, val limit: Long, var unfilled: Long)

    private var isOpen = false
    private var nextId = 1L
    private var lastTradePrice: Long? = null

    /** Every order with unfilled shares, earliest (lowest ID) first. */
    private val waiting = ArrayList<Order>()

    fun run(command: Command) = when (command) {
        is Submit -> submit(command)
        is Cancel -> cancel(command.id)
        Open -> open()
        Close -> close()
    }

    private fun submit(s: Submit) {
        val order = Order(nextId++, s.side, s.price, s.qty)
        emit(Accepted(order.id))
        if (isOpen) tradeOnArrival(order)
        if (order.unfilled == 0L) return
        when (s.type) {
            Type.NORMAL -> waiting.add(order)
            Type.IMMEDIATE -> emit(Cancelled(order.id, order.unfilled))
        }
    }

    private fun tradeOnArrival(order: Order) {
        while (order.unfilled > 0) {
            val other = inPriority(order.side.opposite()).firstOrNull() ?: return
            val canTrade = when (order.side) {
                Side.BUY -> order.limit >= other.limit
                Side.SELL -> other.limit >= order.limit
            }
            if (!canTrade) return
            // The order that was already waiting sets the price.
            when (order.side) {
                Side.BUY -> trade(order, other, other.limit)
                Side.SELL -> trade(other, order, other.limit)
            }
        }
    }

    private fun cancel(id: Long) {
        val order = waiting.find { it.id == id }
        when {
            order != null -> {
                waiting.remove(order)
                emit(Cancelled(id, order.unfilled))
            }
            id in 1 until nextId -> emit(Refused("order has no waiting shares"))
            else -> emit(Refused("no such order"))
        }
    }

    private fun open() {
        if (isOpen) return emit(Refused("market is already open"))
        runAuction()
        isOpen = true
    }

    private fun close() {
        if (!isOpen) return emit(Refused("market is already closed"))
        isOpen = false
    }

    private class Outcome(val price: Long, val volume: Long, val gap: Long)

    private fun runAuction() {
        val best = auctionPrices().map(::outcomeAt).minWith(
            compareByDescending<Outcome> { it.volume }
                .thenBy { it.gap }
                .thenBy { o -> lastTradePrice?.let { Math.abs(o.price - it) } ?: 0L }
                .thenBy { it.price },
        )
        if (best.volume == 0L) return
        emit(Auction(best.volume, best.price))

        val buyers = inPriority(Side.BUY).filter { it.limit >= best.price }
        val sellers = inPriority(Side.SELL).filter { it.limit <= best.price }
        var left = best.volume
        var b = 0
        var s = 0
        while (left > 0) {
            left -= trade(buyers[b], sellers[s], best.price)
            if (buyers[b].unfilled == 0L) b++
            if (sellers[s].unfilled == 0L) s++
        }
    }

    /**
     * Every price that could win the auction. Any whole cent is allowed, but
     * demand and supply only change right next to a limit. That splits all
     * prices into ranges with the same volume and gap throughout. Within a
     * range the winner is either the last trade price or one of the two ends,
     * and all of those are here.
     */
    private fun auctionPrices(): List<Long> {
        val prices = sortedSetOf(MIN_PRICE, MAX_PRICE)
        lastTradePrice?.let { prices.add(it) }
        for (order in waiting) {
            prices.add(order.limit - 1)
            prices.add(order.limit)
            prices.add(order.limit + 1)
        }
        return prices.filter { it in MIN_PRICE..MAX_PRICE }
    }

    private fun outcomeAt(price: Long): Outcome {
        var demand = 0L
        var supply = 0L
        for (order in waiting) {
            when (order.side) {
                Side.BUY -> if (order.limit >= price) demand = Math.addExact(demand, order.unfilled)
                Side.SELL -> if (order.limit <= price) supply = Math.addExact(supply, order.unfilled)
            }
        }
        return Outcome(price, minOf(demand, supply), Math.abs(demand - supply))
    }

    /** Waiting orders on one side: best price first, then earliest. */
    private fun inPriority(side: Side): List<Order> {
        val best = when (side) {
            Side.BUY -> compareByDescending<Order> { it.limit }
            Side.SELL -> compareBy<Order> { it.limit }
        }
        return waiting.filter { it.side == side }.sortedWith(best.thenBy { it.id })
    }

    /** Trades as many shares as both orders allow, and returns how many. */
    private fun trade(buy: Order, sell: Order, price: Long): Long {
        val qty = minOf(buy.unfilled, sell.unfilled)
        check(qty > 0 && buy.limit >= price && sell.limit <= price) { "impossible trade" }
        buy.unfilled -= qty
        sell.unfilled -= qty
        lastTradePrice = price
        emit(Trade(buy.id, sell.id, qty, price))
        waiting.removeAll { it.unfilled == 0L }
        return qty
    }

    private fun Side.opposite() = if (this == Side.BUY) Side.SELL else Side.BUY
}
