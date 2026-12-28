/* stockExchange - a mock stock exchange, driven by a file of commands */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "book.h"

#define MAX_ARGS 5		/* one more than any command uses */
#define MAX_NUM 1000000000L	/* largest quantity, id, or price in cents */

static struct book book;
static long line_no = 0;

static void reject(why)
char *why;
{
	printf("line %ld rejected: %s\n", line_no, why);
}

/* parse a whole number from 1 to MAX_NUM; returns 0 if s isn't one */
static long parse_num(s)
char *s;
{
	long n;

	n = 0;
	for (; *s >= '0' && *s <= '9'; s++) {
		n = n * 10 + (*s - '0');
		if (n > MAX_NUM)
			return 0;
	}
	return *s == '\0' ? n : 0;
}

/* parse dollars, as 10, 10.5 or 10.50, into cents; returns 0 if invalid */
static long parse_price(s)
char *s;
{
	long n;
	int places;

	if (*s < '0' || *s > '9')
		return 0;
	n = 0;
	places = -1;		/* digits after the point, -1 before it */
	for (; *s != '\0'; s++) {
		if (*s == '.' && places < 0) {
			places = 0;
			continue;
		}
		if (*s < '0' || *s > '9' || places == 2)
			return 0;
		n = n * 10 + (*s - '0');
		if (n > MAX_NUM)
			return 0;
		if (places >= 0)
			places++;
	}
	if (places == 0)	/* "10." */
		return 0;
	if (places < 0)
		n *= 100;
	else if (places == 1)
		n *= 10;
	return n <= MAX_NUM ? n : 0;
}

static void print_trade(buy, sell, qty, price)
struct order *buy, *sell;
long qty, price;
{
	printf("  trade: %ld at %ld.%02ld (buy order %ld, sell order %ld)\n",
	    qty, price / 100, price % 100, buy->id, sell->id);
}

static void print_auction(qty, price)
long qty, price;
{
	if (qty == 0)
		printf("auction: nothing matched\n");
	else
		printf("auction: %ld shares at %ld.%02ld\n", qty,
		    price / 100, price % 100);
}

static void print_cancel(id, qty)
long id, qty;
{
	printf("cancelled order %ld: %ld shares\n", id, qty);
}

/* returns 0 only if out of memory */
static int do_order(side, argc, argv)
int side, argc;
char *argv[];
{
	long qty, price, id, unfilled;
	int type;

	if (argc != 3 && argc != 4) {
		reject("expected BUY or SELL, then shares, price, type");
		return 1;
	}
	if ((qty = parse_num(argv[1])) == 0) {
		reject("bad number of shares");
		return 1;
	}
	if ((price = parse_price(argv[2])) == 0) {
		reject("bad price");
		return 1;
	}
	if (argc == 3 || strcmp(argv[3], "NORMAL") == 0)
		type = NORMAL;
	else if (strcmp(argv[3], "IMMEDIATE") == 0)
		type = IMMEDIATE;
	else {
		reject("order type must be NORMAL or IMMEDIATE");
		return 1;
	}
	printf("order %ld: %s %ld at %ld.%02ld%s\n", book.next_id,
	    side == BUY ? "buy" : "sell", qty, price / 100, price % 100,
	    type == IMMEDIATE ? " immediate" : "");
	id = book_submit(&book, side, type, qty, price, print_trade, &unfilled);
	if (id == 0)
		return 0;
	if (type == IMMEDIATE && unfilled > 0)
		print_cancel(id, unfilled);
	return 1;
}

static void do_cancel(argc, argv)
int argc;
char *argv[];
{
	long id, qty;

	if (argc != 2 || (id = parse_num(argv[1])) == 0) {
		reject("expected CANCEL, then an order id");
		return;
	}
	if ((qty = book_cancel(&book, id)) == 0) {
		reject("no such order is waiting");
		return;
	}
	print_cancel(id, qty);
}

static void do_session(argc, open)
int argc, open;
{
	if (argc != 1)
		reject("OPEN and CLOSE take nothing after them");
	else if (book.is_open == open)
		reject(open ? "market is already open"
		    : "market is already closed");
	else if (open) {
		book_open(&book, print_auction, print_trade);
		printf("market open\n");
	} else {
		book_close(&book);
		printf("market closed\n");
	}
}

/* run one line of input; returns 0 only if out of memory */
static int run_line(line)
char *line;
{
	char *argv[MAX_ARGS], *p;
	int argc;

	argc = 0;
	for (p = strtok(line, " \t\r\n"); p != NULL && argc < MAX_ARGS;
	    p = strtok((char *)NULL, " \t\r\n"))
		argv[argc++] = p;

	if (argc == 0 || argv[0][0] == '#')
		return 1;
	if (strcmp(argv[0], "BUY") == 0)
		return do_order(BUY, argc, argv);
	if (strcmp(argv[0], "SELL") == 0)
		return do_order(SELL, argc, argv);
	if (strcmp(argv[0], "CANCEL") == 0)
		do_cancel(argc, argv);
	else if (strcmp(argv[0], "OPEN") == 0)
		do_session(argc, 1);
	else if (strcmp(argv[0], "CLOSE") == 0)
		do_session(argc, 0);
	else
		reject("unknown command");
	return 1;
}

static void print_waiting(side)
int side;
{
	struct order *o;

	for (o = book.head[side]; o != NULL; o = o->next)
		printf("  order %ld: %s %ld at %ld.%02ld\n", o->id,
		    side == BUY ? "buy" : "sell", o->qty,
		    o->price / 100, o->price % 100);
}

/*
 * Read one line of any length into *line, which grows as needed, and drop its
 * newline. Returns 1 for a line, 0 at the end of the file, -1 if out of memory.
 */
static int read_line(fp, line, cap)
FILE *fp;
char **line;
size_t *cap;
{
	char *p;
	size_t len, n;
	int c;

	len = 0;
	while ((c = getc(fp)) != EOF || len > 0) {
		if (len == *cap) {
			n = *cap ? *cap * 2 : 128;
			if ((p = (char *)realloc(*line, n)) == NULL)
				return -1;
			*line = p;
			*cap = n;
		}
		if (c == EOF || c == '\n') {
			(*line)[len] = '\0';
			return 1;
		}
		/* a zero byte would hide the rest; 1 is just as invalid */
		(*line)[len++] = c == '\0' ? '\001' : c;
	}
	return 0;
}

int main(argc, argv)
int argc;
char *argv[];
{
	FILE *fp;
	char *line;
	size_t cap;
	int got, ok;

	if (argc != 2) {
		fprintf(stderr, "usage: %s file\n", argv[0]);
		return 2;
	}
	if ((fp = fopen(argv[1], "r")) == NULL) {
		perror(argv[1]);
		return 1;
	}
	book_init(&book);
	line = NULL;
	cap = 0;
	ok = 1;
	while (ok && (got = read_line(fp, &line, &cap)) != 0) {
		line_no++;
		ok = got > 0 && run_line(line);
	}
	free(line);
	if (!ok)
		fprintf(stderr, "line %ld: out of memory\n", line_no);
	else if (ferror(fp)) {
		perror(argv[1]);
		ok = 0;
	} else {
		printf("still waiting:\n");
		if (book.head[BUY] == NULL && book.head[SELL] == NULL)
			printf("  none\n");
		print_waiting(SELL);
		print_waiting(BUY);
	}
	fclose(fp);
	book_free(&book);
	return ok ? 0 : 1;
}
