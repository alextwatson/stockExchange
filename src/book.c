/* book.c - the order book and matching engine for one stock */

#include <stdlib.h>
#include "book.h"

void book_init(b)
struct book *b;
{
	b->head[BUY] = NULL;
	b->head[SELL] = NULL;
	b->root[BUY] = NULL;
	b->root[SELL] = NULL;
	b->spare = NULL;
	b->seed = 1;
	b->by_id = NULL;
	b->cap = 0;
	b->next_id = 1;
	b->last_price = 0;
	b->is_open = 0;
}

void book_free(b)
struct book *b;
{
	struct order *o, *next;
	int side;

	for (side = BUY; side <= SELL; side++) {
		for (o = b->head[side]; o != NULL; o = next) {
			next = o->next;
			if (o == o->level->last)
				free(o->level);
			free(o);
		}
	}
	free(b->spare);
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

/* make sure there is a spare level; returns 0 if out of memory */
static int reserve_level(b)
struct book *b;
{
	if (b->spare == NULL)
		b->spare = (struct level *)malloc(sizeof *b->spare);
	return b->spare != NULL;
}

/*
 * The tree is a treap: ordered by price from left to right, and by rank from
 * top to bottom. Random ranks keep it shallow whatever order prices come in.
 */

/* use the spare to add a level for a price that has none */
static struct level *add_level(b, side, price)
struct book *b;
int side;
long price;
{
	struct level *v, *t, **p, **left, **right;

	v = b->spare;
	b->spare = NULL;
	b->seed = (b->seed * 1103515245UL + 12345) & 0xffffffffUL;
	v->rank = b->seed;
	v->price = price;

	p = &b->root[side];
	while (*p != NULL && (*p)->rank >= v->rank)
		p = better(side, price, (*p)->price)
		    ? &(*p)->left : &(*p)->right;

	/* v goes here, and what was here is split around its price */
	t = *p;
	*p = v;
	left = &v->left;
	right = &v->right;
	while (t != NULL) {
		if (better(side, price, t->price)) {
			*right = t;
			right = &t->left;
			t = t->left;
		} else {
			*left = t;
			left = &t->right;
			t = t->right;
		}
	}
	*left = *right = NULL;
	return v;
}

/* take a level that has no orders left out of the tree */
static void remove_level(b, side, v)
struct book *b;
int side;
struct level *v;
{
	struct level *left, *right, **p;

	p = &b->root[side];
	while (*p != v)
		p = better(side, v->price, (*p)->price)
		    ? &(*p)->left : &(*p)->right;

	/* merge the two trees below v into its place */
	left = v->left;
	right = v->right;
	while (left != NULL && right != NULL) {
		if (left->rank >= right->rank) {
			*p = left;
			p = &left->right;
			left = left->right;
		} else {
			*p = right;
			p = &right->left;
			right = right->left;
		}
	}
	*p = left != NULL ? left : right;

	if (b->spare == NULL)
		b->spare = v;
	else
		free(v);
}

/*
 * Add to the waiting list, behind every order at the same or a better price.
 * There must be a spare level.
 */
static void insert(b, o)
struct book *b;
struct order *o;
{
	struct order *prev, *next;
	struct level *v;

	/* prev ends as the last order at the closest price that isn't worse */
	prev = NULL;
	v = b->root[o->side];
	while (v != NULL && v->price != o->price) {
		if (better(o->side, o->price, v->price))
			v = v->left;
		else {
			prev = v->last;
			v = v->right;
		}
	}
	if (v != NULL)
		prev = v->last;
	else
		v = add_level(b, o->side, o->price);
	v->last = o;
	o->level = v;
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

/* take off the waiting list and free */
static void discard(b, o)
struct book *b;
struct order *o;
{
	if (o == o->level->last) {
		if (o->prev != NULL && o->prev->level == o->level)
			o->level->last = o->prev;
		else
			remove_level(b, o->side, o->level);
	}
	if (o->prev != NULL)
		o->prev->next = o->next;
	else
		b->head[o->side] = o->next;
	if (o->next != NULL)
		o->next->prev = o->prev;
	b->by_id[o->id] = NULL;
	free(o);
}

long book_submit(b, side, type, qty, price, on_trade, unfilled)
struct book *b;
int side, type;
long qty, price;
void (*on_trade)();
long *unfilled;
{
	struct order *o, *w;	/* the new order, and the waiting one */
	long id, n;

	/* get all the memory now, as it is too late once trading starts */
	if (!reserve_id(b) || !reserve_level(b))
		return 0;
	o = (struct order *)malloc(sizeof *o);
	if (o == NULL)
		return 0;
	id = b->next_id++;
	o->id = id;
	o->side = side;
	o->type = type;
	o->qty = qty;
	o->price = price;
	o->level = NULL;
	o->prev = o->next = NULL;

	while (b->is_open && o->qty > 0 && (w = b->head[!side]) != NULL
	    && !better(side, w->price, price)) {
		n = o->qty < w->qty ? o->qty : w->qty;
		o->qty -= n;
		w->qty -= n;
		b->last_price = w->price;
		if (side == BUY)
			(*on_trade)(o, w, n, w->price);
		else
			(*on_trade)(w, o, n, w->price);
		if (w->qty == 0)
			discard(b, w);
	}
	*unfilled = o->qty;
	if (o->qty > 0 && type == NORMAL)
		insert(b, o);
	else
		free(o);
	return id;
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
