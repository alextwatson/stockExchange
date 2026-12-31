// book.hpp - the order book and matching engine for one stock

#ifndef BOOK_HPP
#define BOOK_HPP

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <type_traits>

enum class Side { Buy, Sell };

enum class Type {
	Normal,			// unfilled shares wait
	Immediate		// unfilled shares are cancelled
};

// 64 bits everywhere, also in a web page, where long has 32
using OrderId = std::int64_t;	// counts up from 1
using Shares = std::int64_t;
using Price = std::int64_t;	// in cents, from 1 to MAX_PRICE

constexpr Price MAX_PRICE = 0x3fffffff;

// The most shares in one order. All orders that fit in memory together have fewer
// than 64 bits can count.
constexpr Shares MAX_SHARES = 1000000000;

constexpr Side other(Side side)
{
	return side == Side::Buy ? Side::Sell : Side::Buy;
}

// The waiting orders on each side are one list, first to trade first. So that
// a new order can find its place without walking the list, a tree leads to the
// last order in line at each price. It has the same few steps from top to
// bottom however many prices there are: each node picks its branch with the
// next 5 bits of the price, and one at the bottom has 32 prices in a row.

constexpr int BRANCHES = 32;

// what became of a new order
enum class Status {
	Done,
	Invalid,		// its shares or price are not from 1 to the most
	Busy,			// it came from inside a callback of the book
	OutOfMemory
};

// If status is not Done, nothing has changed, and the rest is 0.
struct [[nodiscard]] Submitted {
	Status status;
	OrderId id;
	Shares unfilled;	// left over, which wait or are cancelled
};

struct Node;

struct Order {
	OrderId id;
	Side side;
	Type type;
	Shares qty;		// still unfilled
	Price price;		// limit
	Node *leaf;		// the bottom node for price, once waiting
	Order *prev;
	Order *next;
};

struct Node {
	std::uint32_t used;	// bit n is set if branch n is there
	union {
		Node *node;
		Order *last;	// in a node at the bottom
	} branch[BRANCHES];
};

// Orders and nodes come from blocks that are kept until the book is gone, and
// are used again. Asking malloc for each one is slower, and scatters them.
template <class T, int PER_BLOCK>
class Pool {
	static_assert(std::is_trivial_v<T>);

public:
	Pool() = default;
	~Pool()
	{
		while (blocks_ != nullptr) {
			Block *next = blocks_->next;
			std::free(blocks_);
			blocks_ = next;
		}
	}
	Pool(const Pool &) = delete;
	Pool &operator=(const Pool &) = delete;

	// make sure there are n to take, up to PER_BLOCK; false if out of memory
	bool reserve(std::int64_t n)
	{
		return spares_ >= n || add_block();
	}

	// one that was reserved; what is in it is left over
	T *take()
	{
		Slot *s = spare_;
		spare_ = s->next;
		spares_--;
		return new (&s->item) T;
	}

	void put(T *item)
	{
		put(reinterpret_cast<Slot *>(item));
	}

	// how many are taken now
	std::int64_t taken() const { return made_ - spares_; }

private:
	union Slot {
		T item;
		Slot *next;	// while it is spare
	};
	struct Block {
		Block *next;
		Slot slots[PER_BLOCK];
	};

	void put(Slot *s)
	{
		s->next = spare_;
		spare_ = s;
		spares_++;
	}

	bool add_block()
	{
		auto *b = static_cast<Block *>(std::malloc(sizeof(Block)));
		if (b == nullptr)
			return false;
		b->next = blocks_;
		blocks_ = b;
		made_ += PER_BLOCK;
		for (int i = PER_BLOCK - 1; i >= 0; i--)
			put(&b->slots[i]);
		return true;
	}

	Slot *spare_ = nullptr;
	std::int64_t spares_ = 0;
	std::int64_t made_ = 0;
	Block *blocks_ = nullptr;
};

class Book {
public:
	Book() = default;
	~Book() { std::free(by_id_); }
	Book(const Book &) = delete;
	Book &operator=(const Book &) = delete;

	// The callbacks can look at the book, but not change it: until they
	// return, submit says Busy, and open, close and cancel do nothing.

	// Match a new order if the market is open. A normal order leaves its
	// unfilled shares waiting, an immediate one cancels them. Each trade calls
	// on_trade(const Order &buy, const Order &sell, Shares, Price).
	template <class OnTrade>
	Submitted submit(Side side, Type type, Shares qty, Price price,
	    OnTrade &&on_trade);

	// Trade the waiting orders in an auction, then open the market. Calls
	// on_auction(Shares, Price) once, before any trades. If nothing matches,
	// both are 0. Trades are reported as in submit. Returns false if busy.
	template <class OnAuction, class OnTrade>
	[[nodiscard]] bool open(OnAuction &&on_auction, OnTrade &&on_trade);

	// Until the next open, new orders are collected without matching. Returns
	// false if busy.
	[[nodiscard]] bool close()
	{
		if (busy_)
			return false;
		is_open_ = false;
		return true;
	}

	// returns the shares cancelled, or 0 if no such order is waiting, or busy
	Shares cancel(OrderId id);

	// Is everything linked as it should be? This looks at every order, so it is
	// only for tests.
	bool check() const;

	bool is_open() const { return is_open_; }
	OrderId next_id() const { return next_id_; }

	// the first order to trade on a side, or null; its next is the second
	const Order *first(Side side) const { return at(side).head; }

	// a waiting order, or null
	const Order *find(OrderId id) const
	{
		return id < 1 || id >= next_id_ ? nullptr : by_id_[id];
	}

private:
	struct Line {			// the waiting orders of a side
		Order *head = nullptr;	// first to trade first
		Node *root = nullptr;	// the tree of prices, or null
		Node *near = nullptr;	// the leaf used last, or null
		std::uint32_t near_key = 0;	// and which prices it is for
	};
	struct Auction {
		Shares qty;
		Price price;
	};

	Line &at(Side side) { return lines_[static_cast<int>(side)]; }
	const Line &at(Side side) const { return lines_[static_cast<int>(side)]; }

	// is price a strictly better than price b, for an order on this side?
	static bool better(Side side, Price a, Price b)
	{
		return side == Side::Buy ? a > b : a < b;
	}

	bool reserve();
	Node *find_leaf(Line &line, std::uint32_t key, Order *&prev);
	void remove_leaf(Line &line, std::uint32_t key);
	void insert(Order *o);
	void discard(Order *o);
	Price nearest(Price lo, Price hi) const;
	Auction auction() const;
	bool check(Side side, std::int64_t &orders, std::int64_t &nodes) const;

	Line lines_[2];
	Order **by_id_ = nullptr;	// by_id_[n] is order n, or null if not waiting
	OrderId cap_ = 0;		// slots in by_id_
	Pool<Order, 1024> orders_;
	Pool<Node, 64> nodes_;
	OrderId next_id_ = 1;
	Price last_price_ = 0;		// of the latest trade, 0 if none yet
	bool is_open_ = false;		// do new orders match right away?
	bool busy_ = false;		// is it in the middle of a change?
};

template <class OnTrade>
Submitted Book::submit(Side side, Type type, Shares qty, Price price,
    OnTrade &&on_trade)
{
	if (busy_)
		return {Status::Busy, 0, 0};
	if (qty < 1 || qty > MAX_SHARES || price < 1 || price > MAX_PRICE)
		return {Status::Invalid, 0, 0};
	// get all the memory now, as it is too late once trading starts
	if (!reserve())
		return {Status::OutOfMemory, 0, 0};
	busy_ = true;
	Order order{next_id_++, side, type, qty, price, nullptr, nullptr, nullptr};

	Order *&best = at(other(side)).head;
	while (is_open_ && order.qty > 0 && best != nullptr
	    && !better(side, best->price, price)) {
		Order *w = best;	// the waiting order it trades with
		const Shares n = order.qty < w->qty ? order.qty : w->qty;
		order.qty -= n;
		w->qty -= n;
		last_price_ = w->price;
		if (side == Side::Buy)
			on_trade(order, *w, n, w->price);
		else
			on_trade(*w, order, n, w->price);
		if (w->qty == 0)
			discard(w);
	}
	if (order.qty > 0 && type == Type::Normal) {
		Order *o = orders_.take();
		*o = order;
		insert(o);
	}
	busy_ = false;
	return {Status::Done, order.id, order.qty};
}

template <class OnAuction, class OnTrade>
bool Book::open(OnAuction &&on_auction, OnTrade &&on_trade)
{
	if (busy_)
		return false;
	busy_ = true;
	const Auction a = auction();
	on_auction(a.qty, a.price);
	if (a.qty > 0)
		last_price_ = a.price;
	for (Shares left = a.qty; left > 0; ) {
		Order *buy = at(Side::Buy).head;
		Order *sell = at(Side::Sell).head;
		Shares n = buy->qty < sell->qty ? buy->qty : sell->qty;
		if (n > left)
			n = left;
		left -= n;
		buy->qty -= n;
		sell->qty -= n;
		on_trade(*buy, *sell, n, a.price);
		if (buy->qty == 0)
			discard(buy);
		if (sell->qty == 0)
			discard(sell);
	}
	is_open_ = true;
	busy_ = false;
	return true;
}

#endif
