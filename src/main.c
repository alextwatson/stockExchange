/* stockExchange - a mock stock exchange, driven by a file of commands */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "book.h"
#include "line.h"
#include "log.h"

#define MAX_ARGS 5		/* one more than any command uses */
#define MAX_NUM 1000000000L	/* largest quantity, id, or price in cents */
#define MAX_BATCH 1000		/* most commands that can be saved at once */
#define USUAL_BATCH 100		/* the limit unless another is given */

static struct book book;
static long line_no = 0;	/* the line being run */
static long read_no = 0;	/* the last line read, which may be ahead */

static struct {
	long line_no;
	char *line;
} batch[MAX_BATCH];		/* commands read but not yet run */
static int batched = 0;

static struct log saved;	/* saved.fp is null if there is no log */
static FILE *out;		/* where results go */
static long results = 0;	/* lines of results so far */

/*
 * Number a new line of results, and return the file to print the rest of it
 * to. Recovery gives the same results the same numbers, so a receiver can
 * skip any it has already seen.
 */
static FILE *result()
{
	fprintf(out, "#%ld ", ++results);
	return out;
}

static void reject(why)
char *why;
{
	fprintf(result(), "line %ld rejected: %s\n", line_no, why);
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
	fprintf(result(), "  trade: %ld at %ld.%02ld "
	    "(buy order %ld, sell order %ld)\n", qty,
	    price / 100, price % 100, buy->id, sell->id);
}

static void print_auction(qty, price)
long qty, price;
{
	if (qty == 0)
		fprintf(result(), "auction: nothing matched\n");
	else
		fprintf(result(), "auction: %ld shares at %ld.%02ld\n", qty,
		    price / 100, price % 100);
}

static void print_cancel(id, qty)
long id, qty;
{
	fprintf(result(), "cancelled order %ld: %ld shares\n", id, qty);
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
	fprintf(result(), "order %ld: %s %ld at %ld.%02ld%s\n", book.next_id,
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
		fprintf(result(), "market open\n");
	} else {
		book_close(&book);
		fprintf(result(), "market closed\n");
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

/* is there anything on this line to run? */
static int is_command(line)
char *line;
{
	line += strspn(line, " \t\r\n");
	return *line != '\0' && *line != '#';
}

/*
 * Read past the input lines that led to the saved commands, checking that
 * they are the same commands. Returns 0 on failure, after printing why.
 */
static int skip_saved(in)
struct reader *in;
{
	char *line;
	unsigned long sum;
	int got;

	sum = 0;
	while (read_no < saved.last_line
	    && (got = read_line(in, 1, &line)) != LINE_END) {
		if (got == LINE_FAILED) {
			perror("input");
			return 0;
		}
		read_no++;
		if (is_command(line))
			sum = log_sum(sum, read_no, line);
	}
	if (read_no != saved.last_line || sum != saved.sum) {
		fprintf(stderr, "%s: does not match the start of the input\n",
		    saved.name);
		return 0;
	}
	return 1;
}

/* run a command, line line_no; returns 0 on failure, after printing why */
static int run_command(line)
char *line;
{
	if (run_line(line))
		return 1;
	fprintf(stderr, "line %ld: out of memory\n", line_no);
	return 0;
}

/*
 * Rebuild the book by running the saved commands again. Only the last batch
 * can have crashed before its results were sent, so only its results are
 * printed. Returns 0 on failure, after printing why.
 */
static int recover()
{
	FILE *null;
	char *command;
	long i;
	int ok;

	if (saved.count == 0)
		return 1;
	if ((null = fopen("/dev/null", "w")) == NULL) {
		perror("/dev/null");
		return 0;
	}
	fprintf(stderr, "%s: recovered %ld commands, repeating results of the "
	    "last %ld\n", saved.name, saved.count, saved.last_batch);
	ok = 1;
	for (i = 0; ok && i < saved.count; i++) {
		out = i < saved.count - saved.last_batch ? null : stdout;
		ok = log_next(&saved, &line_no, &command)
		    && run_command(command);
	}
	out = stdout;
	fclose(null);
	return ok;
}

/* send results on now; returns 0 on failure, after printing why */
static int confirm()
{
	if (fflush(stdout) == EOF || ferror(stdout)) {
		perror("output");
		return 0;
	}
	return 1;
}

/* save, run and confirm the batch; returns 0 on failure, after printing why */
static int run_batch()
{
	int i, ok;

	ok = 1;
	if (saved.fp != NULL)
		for (i = 0; ok && i < batched; i++)
			ok = log_append(&saved, batch[i].line_no,
			    batch[i].line, i == batched - 1);
	/* nothing may run until all of it is saved */
	for (i = 0; ok && i < batched; i++) {
		line_no = batch[i].line_no;
		ok = run_command(batch[i].line);
	}
	for (i = 0; i < batched; i++)
		free(batch[i].line);
	batched = 0;
	return ok && confirm();
}

/* add a command to the batch; returns 0 on failure, after printing why */
static int add_command(line)
char *line;
{
	char *p;

	if ((p = (char *)malloc(strlen(line) + 1)) == NULL) {
		fprintf(stderr, "line %ld: out of memory\n", read_no);
		return 0;
	}
	strcpy(p, line);
	batch[batched].line_no = read_no;
	batch[batched++].line = p;
	return 1;
}

/*
 * Run the rest of the input. Each batch is whatever has arrived, up to limit
 * commands: a command never waits for others to join it. Returns 0 on
 * failure, after printing why.
 */
static int run_input(in, limit)
struct reader *in;
int limit;
{
	char *line;
	int got, why;

	for (;;) {
		got = read_line(in, batched == 0, &line);
		why = errno;
		if (got == LINE_READ) {
			read_no++;
			if (is_command(line) && !add_command(line))
				return 0;
			if (batched < limit)
				continue;
		}
		if (batched > 0 && !run_batch())
			return 0;
		if (got == LINE_END)
			return 1;
		if (got == LINE_FAILED) {
			fprintf(stderr, "input: %s\n", strerror(why));
			return 0;
		}
	}
}

int main(argc, argv)
int argc;
char *argv[];
{
	struct reader in;
	long limit;
	int fd, ok;

	limit = argc == 4 ? parse_num(argv[3]) : USUAL_BATCH;
	if (argc < 2 || argc > 4 || limit < 1 || limit > MAX_BATCH) {
		fprintf(stderr, "usage: %s file [log [batch]]\n"
		    "batch is the most commands to save at once, 1 to %d\n",
		    argv[0], MAX_BATCH);
		return 2;
	}
	if ((fd = open(argv[1], O_RDONLY)) < 0) {
		perror(argv[1]);
		return 1;
	}
	reader_init(&in, fd);
	out = stdout;
	book_init(&book);
	ok = 1;
	if (argc > 2)
		ok = log_open(&saved, argv[2]) && skip_saved(&in)
		    && recover() && confirm();
	ok = ok && run_input(&in, (int)limit);
	if (ok) {
		printf("still waiting:\n");
		if (book.head[BUY] == NULL && book.head[SELL] == NULL)
			printf("  none\n");
		print_waiting(SELL);
		print_waiting(BUY);
		ok = confirm();
	}
	reader_free(&in);
	close(fd);
	log_close(&saved);
	book_free(&book);
	return ok ? 0 : 1;
}
