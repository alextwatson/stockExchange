import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import kotlin.system.exitProcess

/** Runs lines of text on one exchange and prints what happens. */
class Session(private val print: (String) -> Unit) {
    private var lineNumber = 0L
    private val exchange = Exchange(::show)

    fun line(text: String) {
        lineNumber++
        when (val parsed = parse(text)) {
            Skip -> {}
            is Invalid -> reject(parsed.reason)
            is Command -> exchange.run(parsed)
        }
    }

    private fun show(event: Event) = when (event) {
        is Accepted -> print("ACCEPTED ${event.id}")
        is Trade -> print("TRADE buy ${event.buyId} sell ${event.sellId} ${event.qty} @ ${dollars(event.price)}")
        is Auction -> print("AUCTION ${event.qty} @ ${dollars(event.price)}")
        is Cancelled -> print("CANCELLED ${event.id} ${event.qty}")
        is Refused -> reject(event.reason)
    }

    private fun reject(reason: String) = print("REJECTED line $lineNumber: $reason")
}

fun dollars(cents: Long) = "${cents / 100}.${(cents % 100).toString().padStart(2, '0')}"

/**
 * Lines end at \n only, so line numbers match text editors and grep. A \r
 * before it is dropped. Bytes are read as Latin-1, which cannot fail; anything
 * that isn't plain ASCII is then an invalid command.
 */
fun runAll(input: InputStream, output: OutputStream) {
    val out = output.bufferedWriter()
    val session = Session { out.write(it); out.write("\n") }
    val line = StringBuilder()
    val reader = input.bufferedReader(Charsets.ISO_8859_1)
    while (true) {
        val c = reader.read()
        if (c == -1 && line.isEmpty()) break
        if (c == -1 || c == '\n'.code) {
            session.line(line.removeSuffix("\r").toString())
            line.setLength(0)
            if (c == -1) break
        } else {
            line.append(c.toChar())
        }
    }
    out.flush()
}

fun main(args: Array<String>) {
    if (args.size > 1) {
        System.err.println("usage: exchange [file]")
        exitProcess(2)
    }
    try {
        val input = if (args.isEmpty()) System.`in` else File(args[0]).inputStream()
        input.use { runAll(it, System.out) }
        if (System.out.checkError()) throw IOException("cannot write output")
    } catch (e: IOException) {
        System.err.println("exchange: ${e.message}")
        exitProcess(1)
    }
}
