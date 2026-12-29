/* book.c - the order book and matching engine for one stock */

#include <stdlib.h>
#include "book.h"

/*
 * Orders and nodes come from blocks that are kept until the book is freed, and
 * are used again. Asking malloc for each one is slower, and scatters them.
 */
#define BLOCK_ORDERS 1024
#define BLOCK_NODES 64

struct order_block {
	struct order_block *next;
	struct order orders[BLOCK_ORDERS];
};

struct node_block {
	struct node_block *next;
	struct node nodes[BLOCK_NODES];
};

#define BITS 5			/* of the price, for each step in the tree */
#define STEPS 6			/* enough for MAX_PRICE */

void book_init(b)
struct book *b;
{
	int side;

	for (side = BUY; side <= SELL; side++) {
		b->head[side] = NULL;
		b->root[side] = NULL;
		b->near[side] = NULL;
		b->near_key[side] = 0;
	}
	b->by_id = NULL;
	b->cap = 0;
	b->unused = NULL;
	b->orders = NULL;
	b->spare = NULL;
	b->spares = 0;
	b->nodes = NULL;
	b->next_id = 1;
	b->last_price = 0;
	b->is_open = 0;
}

void book_free(b)
struct book *b;
{
	struct order_block *o;
	struct node_block *n;

	while ((o = b->orders) != NULL) {
		b->orders = o->next;
		free(o);
	}
	while ((n = b->nodes) != NULL) {
		b->nodes = n->next;
		free(n);
	}
	free(b->by_id);
	book_init(b);
}

/* is price a strictly better than price b, for an order on this side? */
static int better(side, a, b)
int side;
long a, b;
{
	return side == BUY ? a > b : a < b;
}

/* make sure by_id has a slot for next_id; returns 0 if out of memory */
static int reserve_id(b)
struct book *b;
{
	struct order **p;
	long cap;

	if (b->next_id < b->cap)
		return 1;
	cap = b->cap ? b->cap * 2 : 64;
	p = (struct order **)realloc(b->by_id, cap * sizeof *p);
	if (p == NULL)
		return 0;
	b->by_id = p;
	while (b->cap < cap)
		b->by_id[b->cap++] = NULL;
	return 1;
}

/* make sure there is an unused order; returns 0 if out of memory */
static int reserve_order(b)
struct book *b;
{
	struct order_block *k;
	int i;

	if (b->unused != NULL)
		return 1;
	if ((k = (struct order_block *)malloc(sizeof *k)) == NULL)
		return 0;
	k->next = b->orders;
	b->orders = k;
	for (i = BLOCK_ORDERS - 1; i >= 0; i--) {
		k->orders[i].next = b->unused;
		b->unused = &k->orders[i];
	}
	return 1;
}

/* keep a node to use again */
static void put_spare(b, n)
struct book *b;
struct node *n;
{
	n->used = 0;
	n->branch[0].node = b->spare;
	b->spare = n;
	b->spares++;
}

static struct node *take_spare(b)
struct book *b;
{
	struct node *n;

	n = b->spare;
	b->spare = n->branch[0].node;
	b->spares--;
	return n;
}

/* make sure there are nodes for a new price; returns 0 if out of memory */
static int reserve_nodes(b)
struct book *b;
{
	struct node_block *k;
	int i;

	if (b->spares >= STEPS)
		return 1;
	if ((k = (struct node_block *)malloc(sizeof *k)) == NULL)
		return 0;
	k->next = b->nodes;
	b->nodes = k;
	for (i = BLOCK_NODES - 1; i >= 0; i--)
		put_spare(b, &k->nodes[i]);
	return 1;
}

/* the highest bit set in n, which is not 0 */
static int top_bit(n)
unsigned int n;
{
#ifdef __GNUC__
	return 31 - __builtin_clz(n);
#else
	int bit;

	for (bit = 0; n >>= 1; bit++)
		;
	return bit;
#endif
}

/* where a price is in its tree: better prices have lower keys */
#define KEY(side, price) ((side) == BUY ? MAX_PRICE - (price) : (price))

/* the branch that key takes, this many steps above the bottom */
#define BRANCH(key, up) ((int)((key) >> (up) * BITS) & (BRANCHES - 1))

/*
 * Find or add the leaf for key. If it has no orders at key yet, set *prev to
 * the last order at the closest better price, or null if there is none.
 * There must be enough spare nodes.
 */
static struct node *find_leaf(b, side, key, prev)
struct book *b;
int side;
long key;
struct order **prev;
{
	struct node *n, *turn, **p;
	unsigned int lower;
	int up, bit, turn_up;

	*prev = NULL;
	bit = BRANCH(key, 0);
	n = b->near[side];
	if (n != NULL && b->near_key[side] == key >> BITS) {
		if (n->used >> bit & 1)
			return n;
		/* a better price in the same leaf is the closest there is */
		if ((lower = n->used & ((1U << bit) - 1)) != 0) {
			*prev = n->branch[top_bit(lower)].last;
			return n;
		}
	}

	turn = NULL;		/* the lowest node with a better branch */
	turn_up = 0;
	p = &b->root[side];
	for (up = STEPS - 1; ; up--) {
		if ((n = *p) == NULL)
			n = *p = take_spare(b);
		bit = BRANCH(key, up);
		if ((n->used & ((1U << bit) - 1)) != 0) {
			turn = n;
			turn_up = up;
		}
		if (up == 0)
			break;
		if (!(n->used >> bit & 1)) {
			n->used |= 1U << bit;
			n->branch[bit].node = NULL;
		}
		p = &n->branch[bit].node;
	}
	b->near[side] = n;
	b->near_key[side] = key >> BITS;

	if (!(n->used >> bit & 1) && turn != NULL) {
		/* turn off to the closest better branch, then keep worst */
		lower = turn->used & ((1U << BRANCH(key, turn_up)) - 1);
		for (; turn_up > 0; turn_up--) {
			turn = turn->branch[top_bit(lower)].node;
			lower = turn->used;
		}
		*prev = turn->branch[top_bit(lower)].last;
	}
	return n;
}

/* take a leaf that has no orders left out of the tree */
static void remove_leaf(b, side, key)
struct book *b;
int side;
long key;
{
	struct node *path[STEPS], *n;
	int up;

	n = b->root[side];
	for (up = STEPS - 1; up > 0; up--) {
		path[up] = n;
		n = n->branch[BRANCH(key, up)].node;
	}
	if (b->near[side] == n)
		b->near[side] = NULL;
	put_spare(b, n);
	for (up = 1; up < STEPS; up++) {
		n = path[up];
		n->used &= ~(1U << BRANCH(key, up));
		if (n->used != 0)
			return;
		put_spare(b, n);
	}
	b->root[side] = NULL;
}

/*
 * Add to the waiting list, behind every order at the same or a better price.
 * There must be enough spare nodes.
 */
static void insert(b, o)
struct book *b;
struct order *o;
{
	struct order *prev, *next;
	struct node *n;
	long key;
	int bit;

	key = KEY(o->side, o->price);
	bit = BRANCH(key, 0);
	n = find_leaf(b, o->side, key, &prev);
	if (n->used >> bit & 1)
		prev = n->branch[bit].last;
	n->used |= 1U << bit;
	n->branch[bit].last = o;
	o->leaf = n;
	next = prev != NULL ? prev->next : b->head[o->side];
	o->prev = prev;
	o->next = next;
	if (prev != NULL)
		prev->next = o;
	else
		b->head[o->side] = o;
	if (next != NULL)
		next->prev = o;
	b->by_id[o->id] = o;
}

/* take off the waiting list, for a later order to use again */
static void discard(b, o)
struct book *b;
struct order *o;
{
	struct node *n;
	long key;
	int bit;

	key = KEY(o->side, o->price);
	bit = BRANCH(key, 0);
	n = o->leaf;
	if (n->branch[bit].last == o) {
		if (o->prev != NULL && o->prev->price == o->price)
			n->branch[bit].last = o->prev;
		else {
			n->used &= ~(1U << bit);
			if (n->used == 0)
				remove_leaf(b, o->side, key);
		}
	}
	if (o->prev != NULL)
		o->prev->next = o->next;
	else
		b->head[o->side] = o->next;
	if (o->next != NULL)
		o->next->prev = o->prev;
	b->by_id[o->id] = NULL;
	o->next = b->unused;
	b->unused = o;
}

long book_submit(b, side, type, qty, price, on_trade, unfilled)
struct book *b;
int side, type;
long qty, price;
void (*on_trade)();
long *unfilled;
{
	struct order new, *o;	/* the new order, and its place if it waits */
	struct order *w;	/* the waiting order it trades with */
	long n;

	/* get all the memory now, as it is too late once trading starts */
	if (!reserve_id(b) || !reserve_nodes(b) || !reserve_order(b))
		return 0;
	new.id = b->next_id++;
	new.side = side;
	new.type = type;
	new.qty = qty;
	new.price = price;
	new.leaf = NULL;
	new.prev = new.next = NULL;

	while (b->is_open && new.qty > 0 && (w = b->head[!side]) != NULL
	    && !better(side, w->price, price)) {
		n = new.qty < w->qty ? new.qty : w->qty;
		new.qty -= n;
		w->qty -= n;
		b->last_price = w->price;
		if (side == BUY)
			(*on_trade)(&new, w, n, w->price);
		else
			(*on_trade)(w, &new, n, w->price);
		if (w->qty == 0)
			discard(b, w);
	}
	*unfilled = new.qty;
	if (new.qty > 0 && type == NORMAL) {
		o = b->unused;
		b->unused = o->next;
		*o = new;
		insert(b, o);
	}
	return new.id;
}

/* the price from lo to hi closest to the last trade, or lo if none yet */
static long nearest(b, lo, hi)
struct book *b;
long lo, hi;
{
	if (b->last_price <= lo)
		return lo;
	return b->last_price < hi ? b->last_price : hi;
}

static long distance(x, y)
long x, y;
{
	return x > y ? x - y : y - x;
}

/*
 * Find the auction price, and set *qty to the shares that trade there. Both
 * are 0 if nothing matches.
 *
 * Demand at a price is the shares wanted by buyers with that limit or higher.
 * Supply is the shares offered by sellers with that limit or lower. The
 * smaller of the two is what can trade. The best price trades the most, then
 * has the smallest gap between supply and demand, then is closest to the last
 * trade, then is lowest.
 *
 * Supply and demand change only at the orders' limits, so it is enough to walk
 * up through the limits, trying each one and one price from each space between.
 */
static long auction_price(b, qty)
struct book *b;
long *qty;
{
	struct order *bid, *ask, *o;
	long supply, demand, price, next, try, n, gap;
	long best, best_gap;
	int between;

	best = best_gap = *qty = 0;
	supply = demand = 0;
	bid = NULL;		/* the lowest bid not yet passed */
	for (o = b->head[BUY]; o != NULL; o = o->next) {
		demand += o->qty;
		bid = o;
	}
	ask = b->head[SELL];	/* the lowest ask not yet reached */

	/* above the highest bid there is no demand */
	while (bid != NULL) {
		price = bid->price;
		if (ask != NULL && ask->price < price)
			price = ask->price;
		for (; ask != NULL && ask->price == price; ask = ask->next)
			supply += ask->qty;

		for (between = 0; between <= 1; between++) {
			try = price;
			if (between) {
				for (; bid != NULL && bid->price == price;
				    bid = bid->prev)
					demand -= bid->qty;
				if (bid == NULL)
					break;
				next = bid->price;
				if (ask != NULL && ask->price < next)
					next = ask->price;
				if (next == price + 1)
					break;
				try = nearest(b, price + 1, next - 1);
			}
			n = supply < demand ? supply : demand;
			gap = distance(supply, demand);
			if (n > *qty || (n > 0 && n == *qty
			    && (gap < best_gap || (gap == best_gap
			    && b->last_price != 0
			    && distance(try, b->last_price)
			    < distance(best, b->last_price))))) {
				*qty = n;
				best = try;
				best_gap = gap;
			}
		}
	}
	return best;
}

void book_open(b, on_auction, on_trade)
struct book *b;
void (*on_auction)(), (*on_trade)();
{
	struct order *buy, *sell;
	long price, left, n;

	price = auction_price(b, &left);
	(*on_auction)(left, price);
	if (left > 0)
		b->last_price = price;
	while (left > 0) {
		buy = b->head[BUY];
		sell = b->head[SELL];
		n = buy->qty < sell->qty ? buy->qty : sell->qty;
		if (n > left)
			n = left;
		left -= n;
		buy->qty -= n;
		sell->qty -= n;
		(*on_trade)(buy, sell, n, price);
		if (buy->qty == 0)
			discard(b, buy);
		if (sell->qty == 0)
			discard(b, sell);
	}
	b->is_open = 1;
}

void book_close(b)
struct book *b;
{
	b->is_open = 0;
}

long book_cancel(b, id)
struct book *b;
long id;
{
	struct order *o;
	long qty;

	if (id < 1 || id >= b->next_id || (o = b->by_id[id]) == NULL)
		return 0;
	qty = o->qty;
	discard(b, o);
	return qty;
}
