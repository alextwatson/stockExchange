/* book.h - the order book and matching engine for one stock */

#ifndef BOOK_H
#define BOOK_H

#define BUY 0
#define SELL 1

#define NORMAL 0		/* unfilled shares wait */
#define IMMEDIATE 1		/* unfilled shares are cancelled */

struct order {
	long id;
	int side;		/* BUY or SELL */
	int type;		/* NORMAL or IMMEDIATE */
	long qty;		/* shares still unfilled */
	long price;		/* limit, in cents */
	struct order *prev;
	struct order *next;
};

struct book {
	struct order *head[2];	/* waiting orders by side, first to trade first */
	struct order **by_id;	/* by_id[n] is order n, or null if not waiting */
	long cap;		/* slots in by_id */
	long next_id;		/* id the next order will get */
	long last_price;	/* price of the latest trade, 0 if none yet */
	int is_open;		/* do new orders match right away? */
};

/*
 * These have no prototypes, so callers must pass exactly these types.
 * In particular, write long constants as 1L, not 1.
 */

/* void book_init(struct book *b) */
void book_init();

/* void book_free(struct book *b) */
void book_free();

/*
 * long book_submit(struct book *b, int side, int type, long qty, long price,
 *	void (*on_trade)(), long *unfilled)
 *
 * Match a new order if the market is open, then set *unfilled to the shares left over: a NORMAL
 * order leaves them waiting, an IMMEDIATE one cancels them. Returns the
 * order's id, or 0 if out of memory, in which case nothing has changed.
 * Each trade calls on_trade(struct order *buy, struct order *sell, long qty,
 * long price).
 */
long book_submit();

/*
 * void book_open(struct book *b, void (*on_auction)(), void (*on_trade)())
 *
 * Trade the waiting orders in an auction, then open the market. Calls
 * on_auction(long qty, long price) once, before any trades. If nothing
 * matches, both are 0. Trades are reported as in book_submit.
 */
void book_open();

/*
 * void book_close(struct book *b)
 *
 * Until the next book_open, new orders are collected without matching.
 */
void book_close();

/*
 * long book_cancel(struct book *b, long id)
 *
 * Returns the number of shares cancelled, or 0 if no such order is waiting.
 */
long book_cancel();

#endif
