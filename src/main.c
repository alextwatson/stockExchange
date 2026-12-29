/* stockExchange - a mock stock exchange, driven by a file of commands */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "book.h"
#include "fmt.h"
#include "line.h"
#include "log.h"
#include "out.h"

#define MAX_ARGS 5		/* one more than any command uses */
#define MAX_NUM 1000000000L	/* largest quantity, id, or price in cents */
#define MAX_BATCH 50000		/* most commands that can be saved at once */
#define BATCH_TEXT 1048576	/* a batch ends once it has this many bytes */

static struct book book;
static long line_no = 0;	/* the line being run */
static long read_no = 0;	/* the last line read, which may be ahead */

/* commands read but not yet run, when there is a log */
static struct {
	long line_no;
	size_t start;		/* where the command is in batch_text */
} batch[MAX_BATCH];
static int batched = 0;
static char *batch_text = NULL;
static size_t batch_len = 0, batch_cap = 0;

static struct log saved;	/* saved.is_open is 0 if there is no log */
static struct writer out;	/* where results go */
static int muted = 0;		/* count results, but don't send them? */
static long results = 0;	/* lines of results so far */

/*
 * Results are written by hand into a buffer, as printf took most of the time.
 * These each add something at p, and return where it ends.
 */

static char *put_text(p, s)
char *p, *s;
{
	while (*s != '\0')
		*p++ = *s++;
	return p;
}

/* the same for words between quotes, whose length the compiler knows */
#define PUT(p, words) \
	(memcpy(p, words, sizeof words - 1), (p) + sizeof words - 1)

/* cents as dollars, such as 10.05 */
static char *put_price(p, price)
char *p;
long price;
{
	p = fmt_num(p, price / 100);
	*p++ = '.';
	*p++ = (char)('0' + price % 100 / 10);
	*p++ = (char)('0' + price % 10);
	return p;
}

/*
 * Number a new line of results, and return where to put the rest of it, or
 * null if nothing is to be sent. Pass where it ends to end_result. Recovery
 * gives the same results the same numbers, so a receiver can skip any it has
 * already seen.
 */
static char *result()
{
	char *p;

	results++;
	if (muted)
		return NULL;
	p = out_room(&out);
	*p++ = '#';
	p = fmt_num(p, results);
	*p++ = ' ';
	return p;
}

static void end_result(p)
char *p;
{
	*p++ = '\n';
	out_done(&out, p);
}

/* a result that is only words */
static void say(s)
char *s;
{
	char *p;

	if ((p = result()) != NULL)
		end_result(put_text(p, s));
}

static void reject(why)
char *why;
{
	char *p;

	if ((p = result()) == NULL)
		return;
	p = PUT(p, "line ");
	p = fmt_num(p, line_no);
	p = PUT(p, " rejected: ");
	end_result(put_text(p, why));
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
	char *p;

	if ((p = result()) == NULL)
		return;
	p = PUT(p, "  trade: ");
	p = fmt_num(p, qty);
	p = PUT(p, " at ");
	p = put_price(p, price);
	p = PUT(p, " (buy order ");
	p = fmt_num(p, buy->id);
	p = PUT(p, ", sell order ");
	p = fmt_num(p, sell->id);
	*p++ = ')';
	end_result(p);
}

static void print_auction(qty, price)
long qty, price;
{
	char *p;

	if (qty == 0) {
		say("auction: nothing matched");
		return;
	}
	if ((p = result()) == NULL)
		return;
	p = PUT(p, "auction: ");
	p = fmt_num(p, qty);
	p = PUT(p, " shares at ");
	end_result(put_price(p, price));
}

static void print_cancel(id, qty)
long id, qty;
{
	char *p;

	if ((p = result()) == NULL)
		return;
	p = PUT(p, "cancelled order ");
	p = fmt_num(p, id);
	p = PUT(p, ": ");
	p = fmt_num(p, qty);
	end_result(PUT(p, " shares"));
}

/* add an order, such as "order 3: buy 200 at 10.00" */
static char *put_order(p, id, side, qty, price)
char *p;
long id;
int side;
long qty, price;
{
	p = PUT(p, "order ");
	p = fmt_num(p, id);
	p = side == BUY ? PUT(p, ": buy ") : PUT(p, ": sell ");
	p = fmt_num(p, qty);
	p = PUT(p, " at ");
	return put_price(p, price);
}

/* returns 0 only if out of memory */
static int do_order(side, argc, argv)
int side, argc;
char *argv[];
{
	long qty, price, id, unfilled;
	int type;
	char *p;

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
	if ((p = result()) != NULL) {
		p = put_order(p, book.next_id, side, qty, price);
		if (type == IMMEDIATE)
			p = PUT(p, " immediate");
		end_result(p);
	}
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
		say("market open");
	} else {
		book_close(&book);
		say("market closed");
	}
}

/* does c separate the parts of a command? */
static int is_space(c)
int c;
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* run one line of input; returns 0 only if out of memory */
static int run_line(line)
char *line;
{
	char *argv[MAX_ARGS], *p;
	int argc;

	argc = 0;
	p = line;
	while (argc < MAX_ARGS) {
		while (is_space(*p))
			p++;
		if (*p == '\0')
			break;
		argv[argc++] = p;
		while (*p != '\0' && !is_space(*p))
			p++;
		if (*p == '\0')
			break;
		*p++ = '\0';
	}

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
	char *p;

	for (o = book.head[side]; o != NULL; o = o->next) {
		p = put_text(out_room(&out), "  ");
		end_result(put_order(p, o->id, side, o->qty, o->price));
	}
}

/* is there anything on this line to run? */
static int is_command(line)
char *line;
{
	while (is_space(*line))
		line++;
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
	char *command;
	long i;
	int ok;

	if (saved.count == 0)
		return 1;
	fprintf(stderr, "%s: recovered %ld commands, repeating results of the "
	    "last %ld\n", saved.name, saved.count, saved.last_batch);
	ok = 1;
	for (i = 0; ok && i < saved.count; i++) {
		muted = i < saved.count - saved.last_batch;
		ok = log_next(&saved, &line_no, &command)
		    && run_command(command);
	}
	muted = 0;
	return ok;
}

/* send results on now; returns 0 on failure, after printing why */
static int confirm()
{
	if (!out_flush(&out)) {
		perror("output");
		return 0;
	}
	return 1;
}

/* save, run and confirm the batch; returns 0 on failure, after printing why */
static int run_batch()
{
	int i;

	for (i = 0; i < batched; i++)
		if (!log_append(&saved, batch[i].line_no,
		    batch_text + batch[i].start, i == batched - 1))
			return 0;
	/* nothing may run until all of it is saved */
	for (i = 0; i < batched; i++) {
		line_no = batch[i].line_no;
		if (!run_command(batch_text + batch[i].start))
			return 0;
	}
	batched = 0;
	batch_len = 0;
	return confirm();
}

/* add a command to the batch; returns 0 on failure, after printing why */
static int add_command(line)
char *line;
{
	char *p;
	size_t size, cap;

	size = strlen(line) + 1;
	if (batch_len + size > batch_cap) {
		cap = batch_cap ? batch_cap : 65536;
		while (cap < batch_len + size)
			cap *= 2;
		if ((p = (char *)realloc(batch_text, cap)) == NULL) {
			fprintf(stderr, "line %ld: out of memory\n", read_no);
			return 0;
		}
		batch_text = p;
		batch_cap = cap;
	}
	memcpy(batch_text + batch_len, line, size);
	batch[batched].line_no = read_no;
	batch[batched++].start = batch_len;
	batch_len += size;
	return 1;
}

/*
 * Run the rest of the input. With a log, each batch is whatever has arrived,
 * up to limit commands and about BATCH_TEXT bytes: a command never waits for
 * others to join it. Without one, each command runs as it is read. Either way, results are sent before
 * waiting for more input. Returns 0 on failure, after printing why.
 */
static int run_input(in, limit)
struct reader *in;
int limit;
{
	char *line;
	int got, why, idle;

	idle = 1;		/* has everything read been run and confirmed? */
	for (;;) {
		got = read_line(in, idle, &line);
		why = errno;
		if (got == LINE_READ) {
			read_no++;
			if (saved.is_open) {
				if (is_command(line) && !add_command(line))
					return 0;
				idle = batched == 0;
				if (batched < limit && batch_len < BATCH_TEXT)
					continue;
			} else {
				line_no = read_no;
				if (!run_command(line))
					return 0;
				idle = 0;
				continue;
			}
		}
		if (batched > 0 ? !run_batch() : !confirm())
			return 0;
		idle = 1;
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
	char *p;

	limit = argc == 4 ? parse_num(argv[3]) : MAX_BATCH;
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
	out_init(&out, 1);
	book_init(&book);
	ok = 1;
	if (argc > 2)
		ok = log_open(&saved, argv[2]) && skip_saved(&in)
		    && recover() && confirm();
	ok = ok && run_input(&in, (int)limit);
	if (ok) {
		p = put_text(out_room(&out), "still waiting:");
		if (book.head[BUY] == NULL && book.head[SELL] == NULL)
			p = PUT(p, "\n  none");
		end_result(p);
		print_waiting(SELL);
		print_waiting(BUY);
		ok = confirm();
	}
	if (!ok)
		out_flush(&out);	/* results from before the failure */
	reader_free(&in);
	close(fd);
	log_close(&saved);
	free(batch_text);
	book_free(&book);
	return ok ? 0 : 1;
}
