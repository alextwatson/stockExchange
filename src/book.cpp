// book.cpp - the order book and matching engine for one stock

#include "book.hpp"

namespace {

constexpr int BITS = 5;			// of the price, for each step in the tree
constexpr int STEPS = 6;		// enough for MAX_PRICE

static_assert(1 << BITS == BRANCHES && MAX_PRICE >> BITS * STEPS == 0);

// the highest bit set in n, which is not 0
int top_bit(std::uint32_t n)
{
#ifdef __GNUC__
	return 31 - __builtin_clz(n);
#else
	int bit = 0;
	while (n >>= 1)
		bit++;
	return bit;
#endif
}

// where an order's price is in its tree: better prices have lower keys
std::uint32_t key_of(const Order &o)
{
	return static_cast<std::uint32_t>(
	    o.side == Side::Buy ? MAX_PRICE - o.price : o.price);
}

// the branch that key takes, this many steps above the bottom
int branch_of(std::uint32_t key, int up)
{
	return static_cast<int>(key >> up * BITS & (BRANCHES - 1));
}

constexpr std::uint32_t bit_of(int branch)
{
	return std::uint32_t{1} << branch;
}

Shares distance(std::int64_t x, std::int64_t y)
{
	return x > y ? x - y : y - x;
}

} // namespace

// make sure there is all the memory for one more order; false if there isn't
bool Book::reserve()
{
	if (next_id_ >= cap_) {
		const OrderId cap = cap_ != 0 ? cap_ * 2 : 64;
		if (static_cast<std::uint64_t>(cap) > SIZE_MAX / sizeof *by_id_)
			return false;
		void *p = std::realloc(by_id_,
		    static_cast<std::size_t>(cap) * sizeof *by_id_);
		if (p == nullptr)
			return false;
		by_id_ = static_cast<Order **>(p);
		while (cap_ < cap)
			by_id_[cap_++] = nullptr;
	}
	return nodes_.reserve(STEPS) && orders_.reserve(1);
}

// Find or add the leaf for key. If it has no orders at key yet, set prev to
// the last order at the closest better price, or null if there is none.
// There must be enough spare nodes.
Node *Book::find_leaf(Line &line, std::uint32_t key, Order *&prev)
{
	prev = nullptr;
	int bit = branch_of(key, 0);
	Node *n = line.near;
	if (n != nullptr && line.near_key == key >> BITS) {
		if (n->used & bit_of(bit))
			return n;
		// a better price in the same leaf is the closest there is
		const std::uint32_t lower = n->used & (bit_of(bit) - 1);
		if (lower != 0) {
			prev = n->branch[top_bit(lower)].last;
			return n;
		}
	}

	Node *turn = nullptr;	// the lowest node with a better branch
	int turn_up = 0;
	Node **p = &line.root;
	for (int up = STEPS - 1; ; up--) {
		if ((n = *p) == nullptr) {
			n = *p = nodes_.take();
			n->used = 0;
		}
		bit = branch_of(key, up);
		if ((n->used & (bit_of(bit) - 1)) != 0) {
			turn = n;
			turn_up = up;
		}
		if (up == 0)
			break;
		if (!(n->used & bit_of(bit))) {
			n->used |= bit_of(bit);
			n->branch[bit].node = nullptr;
		}
		p = &n->branch[bit].node;
	}
	line.near = n;
	line.near_key = key >> BITS;

	if (!(n->used & bit_of(bit)) && turn != nullptr) {
		// turn off to the closest better branch, then keep worst
		std::uint32_t lower =
		    turn->used & (bit_of(branch_of(key, turn_up)) - 1);
		for (; turn_up > 0; turn_up--) {
			turn = turn->branch[top_bit(lower)].node;
			lower = turn->used;
		}
		prev = turn->branch[top_bit(lower)].last;
	}
	return n;
}

// take a leaf that has no orders left out of the tree
void Book::remove_leaf(Line &line, std::uint32_t key)
{
	Node *path[STEPS];
	Node *n = line.root;
	for (int up = STEPS - 1; up > 0; up--) {
		path[up] = n;
		n = n->branch[branch_of(key, up)].node;
	}
	if (line.near == n)
		line.near = nullptr;
	nodes_.put(n);
	for (int up = 1; up < STEPS; up++) {
		n = path[up];
		n->used &= ~bit_of(branch_of(key, up));
		if (n->used != 0)
			return;
		nodes_.put(n);
	}
	line.root = nullptr;
}

// Add to the waiting list, behind every order at the same or a better price.
// There must be enough spare nodes.
void Book::insert(Order *o)
{
	Line &line = at(o->side);
	const std::uint32_t key = key_of(*o);
	const int bit = branch_of(key, 0);
	Order *prev;
	Node *n = find_leaf(line, key, prev);
	if (n->used & bit_of(bit))
		prev = n->branch[bit].last;
	n->used |= bit_of(bit);
	n->branch[bit].last = o;
	o->leaf = n;
	Order *next = prev != nullptr ? prev->next : line.head;
	o->prev = prev;
	o->next = next;
	if (prev != nullptr)
		prev->next = o;
	else
		line.head = o;
	if (next != nullptr)
		next->prev = o;
	by_id_[o->id] = o;
}

// take off the waiting list, for a later order to use again
void Book::discard(Order *o)
{
	Line &line = at(o->side);
	const std::uint32_t key = key_of(*o);
	const int bit = branch_of(key, 0);
	Node *n = o->leaf;
	if (n->branch[bit].last == o) {
		if (o->prev != nullptr && o->prev->price == o->price)
			n->branch[bit].last = o->prev;
		else {
			n->used &= ~bit_of(bit);
			if (n->used == 0)
				remove_leaf(line, key);
		}
	}
	if (o->prev != nullptr)
		o->prev->next = o->next;
	else
		line.head = o->next;
	if (o->next != nullptr)
		o->next->prev = o->prev;
	by_id_[o->id] = nullptr;
	orders_.put(o);
}

// the price from lo to hi closest to the last trade, or lo if none yet
Price Book::nearest(Price lo, Price hi) const
{
	if (last_price_ <= lo)
		return lo;
	return last_price_ < hi ? last_price_ : hi;
}

// Find the auction price, and the shares that trade there. Both are 0 if
// nothing matches.
//
// Demand at a price is the shares wanted by buyers with that limit or higher.
// Supply is the shares offered by sellers with that limit or lower. The
// smaller of the two is what can trade. The best price trades the most, then
// has the smallest gap between supply and demand, then is closest to the last
// trade, then is lowest.
//
// Supply and demand change only at the orders' limits, so it is enough to walk
// up through the limits, trying each one and one price from each space between.
Book::Auction Book::auction() const
{
	Auction best{0, 0};
	Shares best_gap = 0;
	Shares supply = 0, demand = 0;
	const Order *bid = nullptr;		// the lowest bid not yet passed
	for (const Order *o = first(Side::Buy); o != nullptr; o = o->next) {
		demand += o->qty;
		bid = o;
	}
	const Order *ask = first(Side::Sell);	// the lowest ask not yet reached

	const auto consider = [&](Price price) {
		const Shares n = supply < demand ? supply : demand;
		const Shares gap = distance(supply, demand);
		if (n > best.qty || (n > 0 && n == best.qty
		    && (gap < best_gap || (gap == best_gap && last_price_ != 0
		    && distance(price, last_price_)
		    < distance(best.price, last_price_))))) {
			best = {n, price};
			best_gap = gap;
		}
	};

	// above the highest bid there is no demand
	while (bid != nullptr) {
		Price price = bid->price;
		if (ask != nullptr && ask->price < price)
			price = ask->price;
		for (; ask != nullptr && ask->price == price; ask = ask->next)
			supply += ask->qty;
		consider(price);

		// then the space from here to the next limit
		for (; bid != nullptr && bid->price == price; bid = bid->prev)
			demand -= bid->qty;
		if (bid == nullptr)
			break;
		Price next = bid->price;
		if (ask != nullptr && ask->price < next)
			next = ask->price;
		if (next > price + 1)
			consider(nearest(price + 1, next - 1));
	}
	return best;
}

Shares Book::cancel(OrderId id)
{
	if (busy_ || find(id) == nullptr)
		return 0;
	Order *o = by_id_[id];
	const Shares qty = o->qty;
	discard(o);
	return qty;
}

// Look through one side, and add what it has to orders and nodes.
bool Book::check(Side side, std::int64_t &orders, std::int64_t &nodes) const
{
	const Line &line = at(side);
	std::int64_t prices = 0;
	const Order *prev = nullptr;
	for (const Order *o = line.head; o != nullptr; prev = o, o = o->next) {
		orders++;
		if (o->prev != prev || o->side != side || o->type != Type::Normal
		    || o->qty < 1 || o->qty > MAX_SHARES
		    || o->price < 1 || o->price > MAX_PRICE || find(o->id) != o)
			return false;
		// the best price first, then the oldest
		if (prev != nullptr && (better(side, o->price, prev->price)
		    || (o->price == prev->price && o->id <= prev->id)))
			return false;
		if (o->next != nullptr && o->next->price == o->price)
			continue;
		// the last in line at its price: the tree leads to it
		prices++;
		const std::uint32_t key = key_of(*o);
		const Node *n = line.root;
		for (int up = STEPS - 1; up >= 0; up--) {
			const int bit = branch_of(key, up);
			if (n == nullptr || !(n->used & bit_of(bit)))
				return false;
			if (up == 0) {
				if (n != o->leaf || n->branch[bit].last != o)
					return false;
			} else
				n = n->branch[bit].node;
		}
		if (line.near != nullptr && line.near_key == key >> BITS
		    && line.near != n)
			return false;
	}

	// The tree has no other price, and no node without one. No side is deeper
	// than STEPS, so this needs no more than that of the stack.
	std::int64_t leaves = 0;
	const auto walk = [&](const auto &self, const Node *n, int up) -> bool {
		nodes++;
		if (n->used == 0)
			return false;
		for (int bit = 0; bit < BRANCHES; bit++) {
			if (!(n->used & bit_of(bit)))
				continue;
			if (up == 0)
				leaves++;
			else if (!self(self, n->branch[bit].node, up - 1))
				return false;
		}
		return true;
	};
	return (line.root == nullptr || walk(walk, line.root, STEPS - 1))
	    && leaves == prices;
}

bool Book::check() const
{
	std::int64_t orders = 0, nodes = 0, known = 0;
	if (!check(Side::Buy, orders, nodes) || !check(Side::Sell, orders, nodes))
		return false;
	for (OrderId id = 0; id < cap_; id++)
		known += by_id_[id] != nullptr;
	return known == orders && orders_.taken() == orders
	    && nodes_.taken() == nodes;
}
