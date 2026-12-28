/* book.c - the order book and matching engine for one stock */

#include <stdlib.h>
#include "book.h"

void book_init(b)
struct book *b;
{
	b->head[BUY] = NULL;
	b->head[SELL] = NULL;
	b->by_id = NULL;
	b->cap = 0;
	b->next_id = 1;
}

void book_free(b)
struct book *b;
{
	struct order *o, *next;
	int side;

	for (side = BUY; side <= SELL; side++) {
		for (o = b->head[side]; o != NULL; o = next) {
			next = o->next;
			free(o);
		}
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

/* add to the waiting list, behind every order at the same or a better price */
static void insert(b, o)
struct book *b;
struct order *o;
{
	struct order *prev, *next;

	prev = NULL;
	next = b->head[o->side];
	while (next != NULL && !better(o->side, o->price, next->price)) {
		prev = next;
		next = next->next;
	}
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

	if (!reserve_id(b))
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
	o->prev = o->next = NULL;

	while (o->qty > 0 && (w = b->head[!side]) != NULL
	    && !better(side, w->price, price)) {
		n = o->qty < w->qty ? o->qty : w->qty;
		o->qty -= n;
		w->qty -= n;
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
