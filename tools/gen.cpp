// gen - write random commands for the exchange to standard output
//
// The same line count and seed always give the same file. Every command is
// also run on a real order book, so that cancels can pick waiting orders.

#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>

#include "book.hpp"

namespace {

constexpr std::int64_t MIN_LINES = 20;
constexpr std::int64_t MAX_LINES = 10000000;
constexpr int LINES_PER_SESSION = 1500;
constexpr int MAX_SESSIONS = 10;
constexpr int MAX_BATCH = 200;		// most lines before each OPEN

constexpr int CANCEL_PCT = 10;
constexpr int MISTAKE_PCT = 1;
constexpr int IMMEDIATE_PCT = 20;
constexpr int LARGE_PCT = 5;

constexpr Price LOW_MID = 9500;		// range of the middle price, in cents
constexpr Price HIGH_MID = 10500;

Book book;
std::uint32_t seed;
Price mid = 10000;

// 15 random bits; our own generator, so files match on every machine
std::int64_t rand15()
{
	seed = seed * 1103515245U + 12345U;
	return seed >> 16 & 0x7fff;
}

// a random number from lo to hi
std::int64_t pick(std::int64_t lo, std::int64_t hi)
{
	std::int64_t n = rand15() << 15;
	n |= rand15();
	return lo + n % (hi - lo + 1);
}

bool chance(int pct)
{
	return pick(1, 100) <= pct;
}

void ignore_trade(const Order &, const Order &, Shares, Price) {}
void ignore_auction(Shares, Price) {}

// print a price, sometimes in a shorter form such as 10 or 10.5
void put_price(Price price)
{
	const bool shorten = chance(30);
	std::printf("%" PRId64, price / 100);
	if (shorten && price % 100 == 0)
		return;
	if (shorten && price % 10 == 0)
		std::printf(".%" PRId64, price % 100 / 10);
	else
		std::printf(".%02" PRId64, price % 100);
}

// if apart is set, keep the price from overlapping any waiting order
void put_order(bool apart)
{
	mid += pick(-2, 2);
	if (mid < LOW_MID)
		mid = LOW_MID;
	if (mid > HIGH_MID)
		mid = HIGH_MID;

	const Side side = chance(50) ? Side::Buy : Side::Sell;
	const Type type = chance(IMMEDIATE_PCT) ? Type::Immediate : Type::Normal;
	const Shares qty = chance(LARGE_PCT) ? pick(1000, 5000) : pick(1, 200);

	// near the middle, with buyers a little lower and sellers higher
	Price price = mid + pick(-50, 50);
	price += pick(-50, 50);
	price += side == Side::Buy ? -15 : 15;
	const Order *best = book.first(other(side));
	if (apart && best != nullptr) {
		if (side == Side::Buy && price >= best->price)
			price = best->price - 1;
		if (side == Side::Sell && price <= best->price)
			price = best->price + 1;
	}

	std::printf("%s %" PRId64 " ", side == Side::Buy ? "BUY" : "SELL", qty);
	put_price(price);
	if (type == Type::Immediate)
		std::printf(" IMMEDIATE");
	else if (chance(25))
		std::printf(" NORMAL");
	std::printf("\n");

	if (book.submit(side, type, qty, price, ignore_trade).status
	    != Status::Done) {
		std::fprintf(stderr, "gen: the book did not take an order\n");
		std::exit(1);
	}
}

// cancel a recent waiting order; returns false if it didn't find one
bool put_cancel()
{
	for (int tries = 0; tries < 20; tries++) {
		const OrderId id = book.next_id() - pick(1, 100);
		if (id >= 1 && book.cancel(id) > 0) {
			std::printf("CANCEL %" PRId64 "\n", id);
			return true;
		}
	}
	return false;
}

// a line that the exchange must reject
void put_mistake()
{
	static const char *const bad[] = {
		"BUY 100 99.999",
		"SELL 100 .50",
		"BUY 100 $100.00",
		"SELL 100 0.00",
		"BUY 100 -5.00",
		"SELL 0 100.00",
		"BUY 10.5 100.00",
		"SELL 100",
		"BUY",
		"CANCEL",
		"CANCEL abc",
		"HOLD 100 100.00",
		"buy 100 100.00",
		"SELL 100 100.00 LATER",
		"BUY 100 100.00 NORMAL 5"
	};
	constexpr std::int64_t count = std::size(bad);
	const std::int64_t n = pick(0, count + 5);
	if (n < count)
		std::printf("%s\n", bad[n]);
	else if (n < count + 2)
		std::printf("%s\n", book.is_open() ? "OPEN" : "CLOSE");
	else {
		// an order that is gone, or else one from the future
		OrderId id = pick(1, book.next_id());
		if (book.find(id) != nullptr)
			id = book.next_id() + pick(1000000, 2000000);
		std::printf("CANCEL %" PRId64 "\n", id);
	}
}

void put_lines(std::int64_t n, bool apart)
{
	while (n-- > 0) {
		if (chance(MISTAKE_PCT))
			put_mistake();
		else if (!chance(CANCEL_PCT) || !put_cancel())
			put_order(apart);
	}
}

[[noreturn]] void usage()
{
	std::fprintf(stderr, "usage: gen lines seed\n"
	    "lines is from %" PRId64 " to %" PRId64 "; seed is 0 or more\n",
	    MIN_LINES, MAX_LINES);
	std::exit(2);
}

// parse a whole number, or exit
std::int64_t number(const char *s)
{
	char *end;
	const std::int64_t n = std::strtoll(s, &end, 10);
	if (end == s || *end != '\0' || n < 0)
		usage();
	return n;
}

} // namespace

int main(int argc, char *argv[])
{
	if (argc != 3)
		usage();
	std::int64_t lines = number(argv[1]);
	const std::int64_t start = number(argv[2]);
	if (lines < MIN_LINES || lines > MAX_LINES)
		usage();
	seed = static_cast<std::uint32_t>(start);

	std::printf("# %" PRId64 " lines, seed %" PRId64 "\n", lines, start);
	lines--;
	std::int64_t sessions = lines / LINES_PER_SESSION + 1;
	if (sessions > MAX_SESSIONS)
		sessions = MAX_SESSIONS;
	for (std::int64_t s = 1; s <= sessions; s++) {
		const std::int64_t left = lines / (sessions - s + 1);
		lines -= left;
		std::int64_t batch = left / 5;
		if (batch > MAX_BATCH)
			batch = MAX_BATCH;

		// nothing overlaps in the second session's auction
		put_lines(batch, s == 2);
		std::printf("OPEN\n");
		(void)book.open(ignore_auction, ignore_trade);
		put_lines(left - batch - 2, false);
		std::printf("CLOSE\n");
		(void)book.close();
	}
	if (std::fflush(stdout) != 0 || std::ferror(stdout)) {
		std::perror("gen");
		return 1;
	}
	return 0;
}
