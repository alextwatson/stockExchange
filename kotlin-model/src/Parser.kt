/** Turns one line of text into a command, or into the reason it is invalid. */

const val MIN_PRICE = 1L // cents
const val MAX_PRICE = 1_000_000_000L // cents, $10,000,000.00
const val MIN_QTY = 1L
const val MAX_QTY = 1_000_000_000L

enum class Side { BUY, SELL }

enum class Type { NORMAL, IMMEDIATE }

sealed interface Parsed

data object Skip : Parsed // blank line or comment

data class Invalid(val reason: String) : Parsed

sealed interface Command : Parsed

data class Submit(val side: Side, val type: Type, val qty: Long, val price: Long) : Command

data class Cancel(val id: Long) : Command

data object Open : Command

data object Close : Command

private class Bad(val reason: String) : Exception(reason, null, false, false)

fun parse(line: String): Parsed {
    val words = line.split(' ', '\t').filter { it.isNotEmpty() }
    if (words.isEmpty() || words[0].startsWith("#")) return Skip
    return try {
        when (words[0]) {
            "BUY" -> parseOrder(Side.BUY, words)
            "SELL" -> parseOrder(Side.SELL, words)
            "CANCEL" -> {
                if (words.size != 2) throw Bad("CANCEL needs exactly one order ID")
                if (!isDigits(words[1])) throw Bad("order ID must be a whole number")
                Cancel(toNumber(words[1]))
            }
            "OPEN" -> if (words.size == 1) Open else throw Bad("OPEN takes nothing after it")
            "CLOSE" -> if (words.size == 1) Close else throw Bad("CLOSE takes nothing after it")
            else -> throw Bad("unknown command")
        }
    } catch (e: Bad) {
        Invalid(e.reason)
    }
}

private fun parseOrder(side: Side, words: List<String>): Submit {
    if (words.size < 3) throw Bad("$side needs a number of shares and a price")
    if (words.size > 4) throw Bad("too many words after $side")
    val qty = parseQty(words[1])
    val price = parsePrice(words[2])
    val type = when (words.getOrNull(3)) {
        null, "NORMAL" -> Type.NORMAL
        "IMMEDIATE" -> Type.IMMEDIATE
        else -> throw Bad("order type must be NORMAL or IMMEDIATE")
    }
    return Submit(side, type, qty, price)
}

private fun parseQty(word: String): Long {
    if (!isDigits(word)) throw Bad("shares must be a whole number")
    val qty = toNumber(word)
    if (qty !in MIN_QTY..MAX_QTY) throw Bad("shares must be from 1 to 1000000000")
    return qty
}

/** Accepts 10, 10.5 and 10.50. Returns whole cents. */
private fun parsePrice(word: String): Long {
    val parts = word.split('.')
    val dollars = parts[0]
    val cents = parts.getOrElse(1) { "00" }
    if (parts.size > 2 || !isDigits(dollars) || !isDigits(cents) || cents.length > 2) {
        throw Bad("price must be dollars with at most two decimals")
    }
    val whole = toNumber(dollars)
    // Checked before multiplying, so the multiplication cannot overflow.
    if (whole > MAX_PRICE / 100) throw Bad(PRICE_RANGE)
    val price = whole * 100 + toNumber(cents.padEnd(2, '0'))
    if (price !in MIN_PRICE..MAX_PRICE) throw Bad(PRICE_RANGE)
    return price
}

private const val PRICE_RANGE = "price must be from 0.01 to 10000000.00"

/** Only the ASCII digits 0 to 9, and at least one of them. */
private fun isDigits(word: String) = word.isNotEmpty() && word.all { it in '0'..'9' }

/** A number too big for a Long becomes Long.MAX_VALUE, which is out of range everywhere. */
private fun toNumber(digits: String): Long = digits.toLongOrNull() ?: Long.MAX_VALUE
