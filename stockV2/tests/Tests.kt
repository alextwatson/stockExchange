import java.io.ByteArrayOutputStream
import java.io.File
import java.util.concurrent.atomic.AtomicLong
import java.util.stream.LongStream
import kotlin.random.Random
import kotlin.system.exitProcess

fun main(args: Array<String>) {
    val start = System.nanoTime()
    val what = try {
        when (args.getOrNull(0)) {
            "hand" -> hand()
            "sequences" -> sequences()
            "auctions" -> auctions()
            "random" -> random(args[1].toLong())
            "file" -> args.drop(1).joinToString("\n") { file(it) }
            else -> error("usage: hand | sequences | auctions | random COUNT | file NAME...")
        }
    } catch (e: Throwable) {
        println("FAILED ${args.joinToString(" ")}")
        generateSequence(e) { it.cause }.last().printStackTrace(System.out)
        exitProcess(1)
    }
    println("ok ${args[0]}: $what (${(System.nanoTime() - start) / 1_000_000} ms)")
}

fun engine(input: String): String {
    val out = ByteArrayOutputStream()
    runAll(input.byteInputStream(), out)
    return out.toString()
}

/** Runs the same lines on the engine, the reference and the checker. */
fun compare(lines: List<String>, reference: Reference, checker: Checker? = null) {
    val got = mutableListOf<String>()
    val session = Session { got += it }
    for ((i, text) in lines.withIndex()) {
        got.clear()
        try {
            session.line(text)
            val want = reference.line(text)
            must(got.map { if (it.startsWith("REJECTED")) it.substringBefore(':') else it } == want, "expected $want")
            checker?.after(text, got)
        } catch (e: Throwable) {
            val shown = lines.subList(maxOf(0, i - 100), i + 1).joinToString("\n")
            throw AssertionError("line ${i + 1}: ${e.message}\ngot $got\nafter:\n$shown", e.takeIf { it !is AssertionError })
        }
    }
}

// ---- every short sequence ----

/** Every sequence of exactly `length` commands (so every shorter one too, as its beginning). */
private fun every(alphabet: List<String>, length: Int, before: List<String>, after: List<String>, lo: Long, hi: Long): Long {
    var total = 1L
    repeat(length) { total *= alphabet.size }
    LongStream.range(0, total).parallel().forEach { n ->
        val lines = ArrayList<String>(before)
        var rest = n
        repeat(length) {
            lines += alphabet[(rest % alphabet.size).toInt()]
            rest /= alphabet.size
        }
        lines += after
        compare(lines, Reference(lo, hi))
    }
    return total
}

private fun orders(prices: LongRange, sizes: List<Int>, types: List<String>) =
    listOf("BUY", "SELL").flatMap { side ->
        prices.flatMap { p -> sizes.flatMap { q -> types.map { "$side $q ${dollars(p)}$it" } } }
    }

private fun sequences(): String {
    val end = listOf("CLOSE", "OPEN") + (1..6).map { "CANCEL $it" }
    val all = orders(1L..3L, listOf(1, 2), listOf("", " IMMEDIATE")) + listOf("OPEN", "CLOSE", "CANCEL 1", "CANCEL 2")
    val few = orders(1L..2L, listOf(1, 2), listOf("")) + listOf("OPEN", "CLOSE", "CANCEL 1", "CANCEL 2")
    val a = every(all, 4, emptyList(), end, 1, 3)
    val b = every(all, 4, listOf("OPEN"), end, 1, 3)
    val c = every(few, 6, emptyList(), end, 1, 2)
    val d = every(few, 6, listOf("OPEN"), end, 1, 2)
    return "${a + b + c + d} sequences match"
}

/** Every auction of 4 orders at 6 prices and 2 sizes, after each possible last trade. */
private fun auctions(): String {
    val some = orders(1L..6L, listOf(1, 2), listOf(""))
    var total = every(some, 4, emptyList(), listOf("OPEN"), 1, 6)
    for (last in 1L..6L) {
        val p = dollars(last)
        total += every(some, 4, listOf("OPEN", "BUY 1 $p", "SELL 1 $p", "CLOSE"), listOf("OPEN"), 1, 6)
    }
    return "$total auctions match"
}

// ---- random ----

private fun random(count: Long): String {
    val commands = AtomicLong()
    LongStream.range(0, count).parallel().forEach { seed ->
        val r = Random(seed)
        val width = r.nextLong(1, 13)
        val lo = listOf(1L, 9_995L, MAX_PRICE - width + 1)[r.nextInt(3)]
        val hi = lo + width - 1
        val unit = if (r.nextInt(4) == 0) 200_000_000L else 1L // 5 units is the largest order
        val lines = ArrayList<String>()
        val toggle = r.nextInt(2, 12)
        repeat(r.nextInt(10, 80)) {
            lines += when {
                r.nextInt(100) < toggle -> if (r.nextInt(8) == 0) listOf("OPEN", "CLOSE").random(r) else "TOGGLE"
                r.nextInt(100) < 12 -> "CANCEL ${r.nextInt(0, lines.size + 2)}"
                r.nextInt(100) < 2 -> listOf("", "# note", "BUY 0 1", "SELL 1 0.00", "buy 1 1", "SELL 1 1.").random(r)
                else -> {
                    var price = dollars(r.nextLong(lo, hi + 1))
                    if (r.nextBoolean()) price = price.removeSuffix("0").removeSuffix(".0")
                    val type = listOf("", "", " NORMAL", " IMMEDIATE").random(r)
                    "${listOf("BUY", "SELL").random(r)} ${r.nextLong(1, 6) * unit} $price$type"
                }
            }
        }
        var open = false
        for (i in lines.indices) {
            if (lines[i] == "TOGGLE") lines[i] = if (open) "CLOSE" else "OPEN"
            if (lines[i] == "OPEN") open = true
            if (lines[i] == "CLOSE") open = false
        }
        // Cancelling everything at the end shows what each side thought was left.
        for (id in 1..lines.size) lines += "CANCEL $id"
        try {
            compare(lines, Reference(lo, hi, unit), Checker())
        } catch (e: AssertionError) {
            throw AssertionError("seed $seed, ${e.message}")
        }
        commands.addAndGet(lines.size.toLong())
    }
    return "$count random runs, $commands commands match"
}

// ---- whole files from the generator ----

private fun file(name: String): String {
    val lines = File(name).readLines()
    val prices = lines.mapNotNull {
        Regex("""(?:BUY|SELL) \d+ (\d+(?:\.\d\d?)?)( .*)?""").matchEntire(it)?.groupValues?.get(1)
    }.map { it.toBigDecimal().movePointRight(2).toLong() }.filter { it > 0 }
    compare(lines + (1..lines.size).map { "CANCEL $it" }, Reference(prices.min(), prices.max()), Checker())
    return "$name, ${lines.size} lines match"
}
