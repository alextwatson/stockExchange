// book_test - the order book against a slow and simple one, and used wrongly
//
// The simple one looks at every order each time, and tries every price in an
// auction, so it is easy to see that it is right. Both get the same random
// orders. After each, their trades and what waits must be the same, and the
// links of the real one must be whole.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../src/book.hpp"

namespace {

void require(bool ok, const char *what, int line)
{
	if (ok)
		return;
	std::printf("FAILED line %d: %s\n", line, what);
	std::exit(1);
}
#define REQUIRE(what) require((what), #what, __LINE__)

struct Trade {
	OrderId buy, sell;
	Shares qty;
	Price price;
	bool operator==(const Trade &t) const
	{
		return buy == t.buy && sell == t.sell && qty == t.qty
		    && price == t.price;
	}
};

class Simple {
public:
	struct Waiting {
		OrderId id;
		Side side;
		Shares qty;
		Price price;
	};
	std::vector<Waiting> waiting;	// the oldest first
	std::vector<Trade> trades;
	bool is_open = false;

	Shares submit(Side side, Type type, Shares qty, Price price)
	{
		const OrderId id = next_id_++;
		while (is_open && qty > 0) {
			Waiting *w = best(other(side));
			if (w == nullptr || (side == Side::Buy ? w->price > price
			    : w->price < price))
				break;
			const Shares n = qty < w->qty ? qty : w->qty;
			trades.push_back(side == Side::Buy
			    ? Trade{id, w->id, n, w->price}
			    : Trade{w->id, id, n, w->price});
			last_ = w->price;
			qty -= n;
			w->qty -= n;
			drop_empty();
		}
		if (qty > 0 && type == Type::Normal)
			waiting.push_back({id, side, qty, price});
		return qty;
	}

	void open(Price most)
	{
		Price at = 0;
		Shares volume = 0, gap = 0;
		for (Price p = 1; p <= most; p++) {
			Shares demand = 0, supply = 0;
			for (const Waiting &w : waiting) {
				if (w.side == Side::Buy && w.price >= p)
					demand += w.qty;
				if (w.side == Side::Sell && w.price <= p)
					supply += w.qty;
			}
			const Shares v = demand < supply ? demand : supply;
			const Shares g = std::llabs(demand - supply);
			if (v > volume || (v > 0 && v == volume && (g < gap
			    || (g == gap && last_ != 0
			    && std::llabs(p - last_) < std::llabs(at - last_))))) {
				at = p;
				volume = v;
				gap = g;
			}
		}
		if (volume > 0)
			last_ = at;
		while (volume > 0) {
			Waiting *buy = best(Side::Buy), *sell = best(Side::Sell);
			Shares n = buy->qty < sell->qty ? buy->qty : sell->qty;
			if (n > volume)
				n = volume;
			trades.push_back({buy->id, sell->id, n, at});
			buy->qty -= n;
			sell->qty -= n;
			volume -= n;
			drop_empty();
		}
		is_open = true;
	}

	Shares cancel(OrderId id)
	{
		for (Waiting &w : waiting)
			if (w.id == id) {
				const Shares qty = w.qty;
				w.qty = 0;
				drop_empty();
				return qty;
			}
		return 0;
	}

	Waiting *best(Side side)
	{
		Waiting *found = nullptr;
		for (Waiting &w : waiting)
			if (w.side == side && (found == nullptr
			    || (side == Side::Buy ? w.price > found->price
			    : w.price < found->price)))
				found = &w;
		return found;
	}

private:
	void drop_empty()
	{
		for (std::size_t i = 0; i < waiting.size(); )
			if (waiting[i].qty == 0)
				waiting.erase(waiting.begin()
				    + static_cast<std::ptrdiff_t>(i));
			else
				i++;
	}
	OrderId next_id_ = 1;
	Price last_ = 0;
};

std::uint32_t seed = 1;

std::int64_t pick(std::int64_t lo, std::int64_t hi)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return lo + static_cast<std::int64_t>(seed) % (hi - lo + 1);
}

void same_waiting(const Book &book, const Simple &simple)
{
	std::size_t count = 0;
	for (Side side : {Side::Buy, Side::Sell})
		for (const Order *o = book.first(side); o != nullptr; o = o->next)
			count++;
	REQUIRE(count == simple.waiting.size());
	for (const Simple::Waiting &w : simple.waiting) {
		const Order *o = book.find(w.id);
		REQUIRE(o != nullptr && o->side == w.side && o->qty == w.qty
		    && o->price == w.price);
	}
}

// many random orders near each other, or over all prices
void random_orders(int rounds, int steps, bool wide)
{
	constexpr Price NEAR = 70;	// more than one leaf of the tree
	for (int round = 0; round < rounds; round++) {
		Book book;
		Simple simple;
		std::vector<Trade> trades;
		const auto on_trade = [&](const Order &b, const Order &s, Shares n,
		    Price p) { trades.push_back({b.id, s.id, n, p}); };
		for (int step = 0; step < steps; step++) {
			const std::int64_t what = pick(1, 100);
			if (what <= 3 && !wide) {
				REQUIRE(book.open([](Shares, Price) {}, on_trade));
				simple.open(NEAR);
			} else if (what <= 5) {
				REQUIRE(book.close());
				simple.is_open = false;
			} else if (what <= 30) {
				const OrderId id = pick(0, book.next_id() + 1);
				REQUIRE(book.cancel(id) == simple.cancel(id));
			} else {
				const Side side = pick(0, 1) ? Side::Buy : Side::Sell;
				const Type type = pick(1, 5) == 1 ? Type::Immediate
				    : Type::Normal;
				const Shares qty = pick(1, 20) == 1 ? MAX_SHARES
				    : pick(1, 30);
				const Price price = !wide ? pick(1, NEAR)
				    : pick(1, 10) == 1 ? pick(0, 1) * (MAX_PRICE - 1) + 1
				    : pick(1, MAX_PRICE);
				const Submitted got = book.submit(side, type, qty,
				    price, on_trade);
				REQUIRE(got.status == Status::Done);
				REQUIRE(got.id == book.next_id() - 1);
				REQUIRE(got.unfilled
				    == simple.submit(side, type, qty, price));
			}
			REQUIRE(trades == simple.trades);
			trades.clear();
			simple.trades.clear();
			REQUIRE(book.check());
		}
		same_waiting(book, simple);
		// nothing is left behind when all are gone
		for (OrderId id = 1; id < book.next_id(); id++)
			book.cancel(id);
		REQUIRE(book.check() && book.first(Side::Buy) == nullptr
		    && book.first(Side::Sell) == nullptr);
	}
}

void wrong_numbers()
{
	Book book;
	const auto none = [](const Order &, const Order &, Shares, Price) {};
	constexpr std::int64_t bad[] = {0, -1, INT64_MIN, INT64_MAX};
	for (std::int64_t n : bad) {
		REQUIRE(book.submit(Side::Buy, Type::Normal, n, 10, none).status
		    == Status::Invalid);
		REQUIRE(book.submit(Side::Buy, Type::Normal, 10, n, none).status
		    == Status::Invalid);
		REQUIRE(book.cancel(n) == 0);
	}
	REQUIRE(book.submit(Side::Buy, Type::Normal, MAX_SHARES + 1, 1, none).status
	    == Status::Invalid);
	REQUIRE(book.submit(Side::Buy, Type::Normal, 1, MAX_PRICE + 1, none).status
	    == Status::Invalid);
	REQUIRE(book.next_id() == 1 && book.check());
	REQUIRE(book.submit(Side::Buy, Type::Normal, MAX_SHARES, MAX_PRICE,
	    none).status == Status::Done);
	REQUIRE(book.submit(Side::Buy, Type::Normal, 1, 1, none).id == 2);
	REQUIRE(book.first(Side::Buy)->id == 1 && book.check());
}

// a callback that tries to change the book under its feet
void changes_inside()
{
	Book book;
	int calls = 0;
	const auto none = [](const Order &, const Order &, Shares, Price) {};
	const auto meddle = [&](const Order &buy, const Order &sell, Shares, Price) {
		calls++;
		REQUIRE(book.cancel(buy.id) == 0 && book.cancel(sell.id) == 0);
		REQUIRE(book.submit(Side::Sell, Type::Normal, 1, 1, none).status
		    == Status::Busy);
		REQUIRE(!book.close());
		REQUIRE(!book.open([](Shares, Price) {}, none));
	};
	for (Price p = 1; p <= 3; p++)
		REQUIRE(book.submit(Side::Sell, Type::Normal, 5, p, none).status
		    == Status::Done);
	REQUIRE(book.submit(Side::Buy, Type::Normal, 7, 3, none).id == 4);
	REQUIRE(book.open([&](Shares n, Price) {
		REQUIRE(n == 7 && book.cancel(1) == 0);
	}, meddle));
	REQUIRE(calls == 2 && book.is_open() && book.check());
	REQUIRE(book.submit(Side::Buy, Type::Normal, 20, 3, meddle).unfilled == 12);
	REQUIRE(calls == 4 && book.check());
	REQUIRE(book.cancel(5) == 12);	// and after it all works again
	REQUIRE(book.close() && book.check());
}

// more than 32 bits can count
void large_auction()
{
	Book book;
	Shares sum = 0;
	const auto add = [&](const Order &, const Order &, Shares n, Price) {
		sum += n;
	};
	for (int i = 0; i < 20; i++)
		REQUIRE(book.submit(i % 2 ? Side::Buy : Side::Sell, Type::Normal,
		    MAX_SHARES, 10, add).status == Status::Done);
	REQUIRE(book.open([](Shares n, Price p) {
		REQUIRE(n == 10 * MAX_SHARES && p == 10);
	}, add));
	REQUIRE(sum == 10 * MAX_SHARES && book.check());
}

} // namespace

int main()
{
	wrong_numbers();
	changes_inside();
	large_auction();
	random_orders(60, 400, false);
	random_orders(20, 400, true);
	std::printf("ok the book agrees with a simple one, and withstands wrong use\n");
	return 0;
}
