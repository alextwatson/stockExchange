/*
 * gen - write random commands for the exchange to standard output
 *
 * The same line count and seed always give the same file. Every command is
 * also run on a real order book, so that cancels can pick waiting orders.
 */

#include <stdio.h>
#include <stdlib.h>
#include "book.h"

#define MIN_LINES 20L
#define MAX_LINES 10000000L
#define LINES_PER_SESSION 1500
#define MAX_SESSIONS 10
#define MAX_BATCH 200		/* most lines before each OPEN */

#define CANCEL_PCT 10
#define MISTAKE_PCT 1
#define IMMEDIATE_PCT 20
#define LARGE_PCT 5

#define LOW_MID 9500L		/* range of the middle price, in cents */
#define HIGH_MID 10500L

static struct book book;
static unsigned long seed;
static long mid = 10000;

/* 15 random bits; our own generator, so files match on every machine */
static long rand15()
{
	seed = (seed * 1103515245UL + 12345UL) & 0xffffffffUL;
	return (long)((seed >> 16) & 0x7fff);
}

/* a random number from lo to hi */
static long pick(lo, hi)
long lo, hi;
{
	long n;

	n = rand15() << 15;
	n |= rand15();
	return lo + n % (hi - lo + 1);
}

static int chance(pct)
int pct;
{
	return pick(1L, 100L) <= pct;
}

static void ignore_trade(buy, sell, qty, price)
struct order *buy, *sell;
long qty, price;
{
}

static void ignore_auction(qty, price)
long qty, price;
{
}

/* print a price, sometimes in a shorter form such as 10 or 10.5 */
static void put_price(price)
long price;
{
	int shorten;

	shorten = chance(30);
	if (shorten && price % 100 == 0)
		printf("%ld", price / 100);
	else if (shorten && price % 10 == 0)
		printf("%ld.%ld", price / 100, price % 100 / 10);
	else
		printf("%ld.%02ld", price / 100, price % 100);
}

/* if apart is set, keep the price from overlapping any waiting order */
static void put_order(apart)
int apart;
{
	struct order *other;
	long qty, price, unfilled;
	int side, type;

	mid += pick(-2L, 2L);
	if (mid < LOW_MID)
		mid = LOW_MID;
	if (mid > HIGH_MID)
		mid = HIGH_MID;

	side = chance(50) ? BUY : SELL;
	type = chance(IMMEDIATE_PCT) ? IMMEDIATE : NORMAL;
	qty = chance(LARGE_PCT) ? pick(1000L, 5000L) : pick(1L, 200L);

	/* near the middle, with buyers a little lower and sellers higher */
	price = mid + pick(-50L, 50L) + pick(-50L, 50L);
	price += side == BUY ? -15 : 15;
	other = book.head[!side];
	if (apart && other != NULL) {
		if (side == BUY && price >= other->price)
			price = other->price - 1;
		if (side == SELL && price <= other->price)
			price = other->price + 1;
	}

	printf("%s %ld ", side == BUY ? "BUY" : "SELL", qty);
	put_price(price);
	if (type == IMMEDIATE)
		printf(" IMMEDIATE");
	else if (chance(25))
		printf(" NORMAL");
	printf("\n");

	if (book_submit(&book, side, type, qty, price, ignore_trade,
	    &unfilled) == 0) {
		fprintf(stderr, "gen: out of memory\n");
		exit(1);
	}
}

/* cancel a recent waiting order; returns 0 if it didn't find one */
static int put_cancel()
{
	long id;
	int tries;

	for (tries = 0; tries < 20; tries++) {
		id = book.next_id - pick(1L, 100L);
		if (id >= 1 && book_cancel(&book, id) > 0) {
			printf("CANCEL %ld\n", id);
			return 1;
		}
	}
	return 0;
}

/* a line that the exchange must reject */
static void put_mistake()
{
	static char *bad[] = {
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
	long count, n, id;

	count = sizeof bad / sizeof bad[0];
	n = pick(0L, count + 5);
	if (n < count)
		printf("%s\n", bad[n]);
	else if (n < count + 2)
		printf("%s\n", book.is_open ? "OPEN" : "CLOSE");
	else {
		/* an order that is gone, or else one from the future */
		id = pick(1L, book.next_id);
		if (id < book.next_id && book.by_id[id] != NULL)
			id = book.next_id + pick(1000000L, 2000000L);
		printf("CANCEL %ld\n", id);
	}
}

static void put_lines(n, apart)
long n;
int apart;
{
	while (n-- > 0) {
		if (chance(MISTAKE_PCT))
			put_mistake();
		else if (!chance(CANCEL_PCT) || !put_cancel())
			put_order(apart);
	}
}

static void usage()
{
	fprintf(stderr, "usage: gen lines seed\n");
	fprintf(stderr, "lines is from %ld to %ld; seed is 0 or more\n",
	    MIN_LINES, MAX_LINES);
	exit(2);
}

/* parse a whole number, or exit */
static long number(s)
char *s;
{
	char *end;
	long n;

	n = strtol(s, &end, 10);
	if (end == s || *end != '\0' || n < 0)
		usage();
	return n;
}

int main(argc, argv)
int argc;
char *argv[];
{
	long lines, start, sessions, s, left, batch;

	if (argc != 3)
		usage();
	lines = number(argv[1]);
	start = number(argv[2]);
	if (lines < MIN_LINES || lines > MAX_LINES)
		usage();
	seed = (unsigned long)start & 0xffffffffUL;
	book_init(&book);

	printf("# %ld lines, seed %ld\n", lines, start);
	lines--;
	sessions = lines / LINES_PER_SESSION + 1;
	if (sessions > MAX_SESSIONS)
		sessions = MAX_SESSIONS;
	for (s = 1; s <= sessions; s++) {
		left = lines / (sessions - s + 1);
		lines -= left;
		batch = left / 5;
		if (batch > MAX_BATCH)
			batch = MAX_BATCH;

		/* nothing overlaps in the second session's auction */
		put_lines(batch, s == 2);
		printf("OPEN\n");
		book_open(&book, ignore_auction, ignore_trade);
		put_lines(left - batch - 2, 0);
		printf("CLOSE\n");
		book_close(&book);
	}
	book_free(&book);
	if (fflush(stdout) != 0 || ferror(stdout)) {
		perror("gen");
		return 1;
	}
	return 0;
}
