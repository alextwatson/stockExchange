// engine.cpp - the exchange for a web page. It is src/main.cpp itself, which the
// page gives its commands a few at a time, in place of a file.

#define main exchange_main
#include "../src/main.cpp"
#undef main

#include <optional>

#define EXPORT(name) extern "C" __attribute__((export_name(name)))

namespace {

Buffer input;				// where the page writes commands
std::optional<Exchange> exchange;
std::int64_t lines = 0;			// how many it got

} // namespace

// Prices and shares go to and from the page as double, which is what its
// numbers are, and which holds them exactly.

// room for size bytes of commands and a zero byte, or null if out of memory
EXPORT("room") char *page_room(std::size_t size)
{
	return input.grow(size + 1, 1024) ? input.data() : nullptr;
}

// begin with an empty book, closed
EXPORT("start") void page_start()
{
	exchange.emplace(1);
	lines = 0;
}

// the price of the first order waiting on a side, 0 for buyers and 1 for
// sellers, or 0 if there is none
EXPORT("best") double page_best(int side)
{
	const Order *o = exchange->book().first(static_cast<Side>(side));
	return o == nullptr ? 0 : static_cast<double>(o->price);
}

// Would an order for qty shares at this price trade in full? The other side has
// its first to trade first, so the shares it can have come before all others.
EXPORT("fills") int page_fills(int side, double price, double qty)
{
	const bool buys = static_cast<Side>(side) == Side::Buy;
	const auto limit = static_cast<Price>(price);
	auto left = static_cast<Shares>(qty);
	const Order *o = exchange->book().first(other(static_cast<Side>(side)));
	for (; o != nullptr && left > 0; o = o->next) {
		if (buys ? o->price > limit : o->price < limit)
			break;
		left -= o->qty;
	}
	return left <= 0;
}

// Run the lines in the first size bytes of the room, and send their results.
// Returns 0 if out of memory, and then the exchange must start again.
EXPORT("run") int page_run(std::size_t size)
{
	char *const stop = input.data() + size;
	// a zero byte would hide the rest of its line: see Reader::next
	for (char *p = input.data(); p < stop; p++)
		if (*p == '\0')
			*p = '\1';
	bool ok = true;
	for (char *line = input.data(); ok && line < stop; ) {
		auto *end = static_cast<char *>(std::memchr(line, '\n',
		    static_cast<std::size_t>(stop - line)));
		if (end == nullptr)
			end = stop;
		*end = '\0';
		ok = exchange->run(line, ++lines);
		line = end + 1;
	}
	return exchange->flush() && ok;
}
