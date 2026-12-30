// stockExchange - a mock stock exchange, driven by a file of commands

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <initializer_list>

#include "book.hpp"
#include "fmt.hpp"
#include "line.hpp"
#include "log.hpp"
#include "out.hpp"

namespace {

constexpr int MAX_ARGS = 5;		// one more than any command uses
constexpr std::int64_t MAX_NUM = 1000000000;	// largest quantity, id, or price in cents
constexpr int MAX_BATCH = 50000;	// most commands that can be saved at once
constexpr std::size_t BATCH_TEXT = 1048576;	// a batch ends once it has this many bytes

// Results are written by hand into a buffer, as printf took most of the time.
// These each add something at p, and return where it ends.

char *put_text(char *p, const char *s)
{
	while (*s != '\0')
		*p++ = *s++;
	return p;
}

// the same for words between quotes, whose length the compiler knows
template <std::size_t N>
char *put(char *p, const char (&words)[N])
{
	std::memcpy(p, words, N - 1);
	return p + N - 1;
}

// cents as dollars, such as 10.05
char *put_price(char *p, Price price)
{
	p = fmt_num(p, price / 100);
	*p++ = '.';
	*p++ = static_cast<char>('0' + price % 100 / 10);
	*p++ = static_cast<char>('0' + price % 10);
	return p;
}

// an order, such as "order 3: buy 200 at 10.00"
char *put_order(char *p, OrderId id, Side side, Shares qty, Price price)
{
	p = put(p, "order ");
	p = fmt_num(p, id);
	p = side == Side::Buy ? put(p, ": buy ") : put(p, ": sell ");
	p = fmt_num(p, qty);
	p = put(p, " at ");
	return put_price(p, price);
}

// parse a whole number from 1 to MAX_NUM; returns 0 if s isn't one
std::int64_t parse_num(const char *s)
{
	std::int64_t n = 0;
	for (; *s >= '0' && *s <= '9'; s++) {
		n = n * 10 + (*s - '0');
		if (n > MAX_NUM)
			return 0;
	}
	return *s == '\0' ? n : 0;
}

// parse dollars, as 10, 10.5 or 10.50, into cents; returns 0 if invalid
Price parse_price(const char *s)
{
	if (*s < '0' || *s > '9')
		return 0;
	Price n = 0;
	int places = -1;	// digits after the point, -1 before it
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
	if (places == 0)	// "10."
		return 0;
	if (places < 0)
		n *= 100;
	else if (places == 1)
		n *= 10;
	return n <= MAX_NUM ? n : 0;
}

// does c separate the parts of a command?
bool is_space(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// is there anything on this line to run?
bool is_command(const char *line)
{
	while (is_space(*line))
		line++;
	return *line != '\0' && *line != '#';
}

// The market for one stock: runs commands on its book, and writes the results.
class Exchange {
public:
	explicit Exchange(int fd) : out_(fd) {}

	// run a line of input, which is changed; false only if out of memory
	bool run(char *line, std::int64_t line_no);

	// count results, but don't send them?
	void mute(bool muted) { muted_ = muted; }

	// send results on now; returns false on failure, and errno says why
	bool flush() { return out_.flush(); }

	void print_waiting();
	const Book &book() const { return book_; }

private:
	char *result();
	void end_line(char *p);
	void say(const char *s);
	void reject(const char *why);
	void print_trade(const Order &buy, const Order &sell, Shares, Price);
	void print_auction(Shares, Price);
	void print_cancel(OrderId, Shares);
	bool order(Side side, int argc, char *argv[]);
	void cancel(int argc, char *argv[]);
	void session(int argc, bool open);

	Book book_;
	Writer out_;			// where results go
	bool muted_ = false;
	std::int64_t results_ = 0;	// lines of results so far
	std::int64_t line_no_ = 0;	// the line being run
};

// Number a new line of results, and return where to put the rest of it, or
// null if nothing is to be sent. Pass where it ends to end_line. Recovery
// gives the same results the same numbers, so a receiver can skip any it has
// already seen.
char *Exchange::result()
{
	results_++;
	if (muted_)
		return nullptr;
	char *p = out_.room();
	*p++ = '#';
	p = fmt_num(p, results_);
	*p++ = ' ';
	return p;
}

void Exchange::end_line(char *p)
{
	*p++ = '\n';
	out_.done(p);
}

// a result that is only words
void Exchange::say(const char *s)
{
	if (char *p = result())
		end_line(put_text(p, s));
}

void Exchange::reject(const char *why)
{
	char *p = result();
	if (p == nullptr)
		return;
	p = put(p, "line ");
	p = fmt_num(p, line_no_);
	p = put(p, " rejected: ");
	end_line(put_text(p, why));
}

void Exchange::print_trade(const Order &buy, const Order &sell, Shares qty,
    Price price)
{
	char *p = result();
	if (p == nullptr)
		return;
	p = put(p, "  trade: ");
	p = fmt_num(p, qty);
	p = put(p, " at ");
	p = put_price(p, price);
	p = put(p, " (buy order ");
	p = fmt_num(p, buy.id);
	p = put(p, ", sell order ");
	p = fmt_num(p, sell.id);
	*p++ = ')';
	end_line(p);
}

void Exchange::print_auction(Shares qty, Price price)
{
	if (qty == 0) {
		say("auction: nothing matched");
		return;
	}
	char *p = result();
	if (p == nullptr)
		return;
	p = put(p, "auction: ");
	p = fmt_num(p, qty);
	p = put(p, " shares at ");
	end_line(put_price(p, price));
}

void Exchange::print_cancel(OrderId id, Shares qty)
{
	char *p = result();
	if (p == nullptr)
		return;
	p = put(p, "cancelled order ");
	p = fmt_num(p, id);
	p = put(p, ": ");
	p = fmt_num(p, qty);
	end_line(put(p, " shares"));
}

// returns false only if out of memory
bool Exchange::order(Side side, int argc, char *argv[])
{
	if (argc != 3 && argc != 4) {
		reject("expected BUY or SELL, then shares, price, type");
		return true;
	}
	const Shares qty = parse_num(argv[1]);
	if (qty == 0) {
		reject("bad number of shares");
		return true;
	}
	const Price price = parse_price(argv[2]);
	if (price == 0) {
		reject("bad price");
		return true;
	}
	Type type = Type::Normal;
	if (argc == 4 && std::strcmp(argv[3], "IMMEDIATE") == 0)
		type = Type::Immediate;
	else if (argc == 4 && std::strcmp(argv[3], "NORMAL") != 0) {
		reject("order type must be NORMAL or IMMEDIATE");
		return true;
	}
	if (char *p = result()) {
		p = put_order(p, book_.next_id(), side, qty, price);
		if (type == Type::Immediate)
			p = put(p, " immediate");
		end_line(p);
	}
	Shares unfilled;
	const OrderId id = book_.submit(side, type, qty, price,
	    [this](const Order &buy, const Order &sell, Shares n, Price at) {
		    print_trade(buy, sell, n, at);
	    }, unfilled);
	if (id == 0)
		return false;
	if (type == Type::Immediate && unfilled > 0)
		print_cancel(id, unfilled);
	return true;
}

void Exchange::cancel(int argc, char *argv[])
{
	const OrderId id = argc == 2 ? parse_num(argv[1]) : 0;
	if (id == 0) {
		reject("expected CANCEL, then an order id");
		return;
	}
	const Shares qty = book_.cancel(id);
	if (qty == 0) {
		reject("no such order is waiting");
		return;
	}
	print_cancel(id, qty);
}

void Exchange::session(int argc, bool open)
{
	if (argc != 1)
		reject("OPEN and CLOSE take nothing after them");
	else if (book_.is_open() == open)
		reject(open ? "market is already open"
		    : "market is already closed");
	else if (open) {
		book_.open(
		    [this](Shares n, Price at) { print_auction(n, at); },
		    [this](const Order &buy, const Order &sell, Shares n, Price at) {
			    print_trade(buy, sell, n, at);
		    });
		say("market open");
	} else {
		book_.close();
		say("market closed");
	}
}

bool Exchange::run(char *line, std::int64_t line_no)
{
	line_no_ = line_no;
	char *argv[MAX_ARGS];
	int argc = 0;
	for (char *p = line; argc < MAX_ARGS; ) {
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
		return true;
	if (std::strcmp(argv[0], "BUY") == 0)
		return order(Side::Buy, argc, argv);
	if (std::strcmp(argv[0], "SELL") == 0)
		return order(Side::Sell, argc, argv);
	if (std::strcmp(argv[0], "CANCEL") == 0)
		cancel(argc, argv);
	else if (std::strcmp(argv[0], "OPEN") == 0)
		session(argc, true);
	else if (std::strcmp(argv[0], "CLOSE") == 0)
		session(argc, false);
	else
		reject("unknown command");
	return true;
}

// a report of the orders that still wait, which is not numbered
void Exchange::print_waiting()
{
	char *p = put(out_.room(), "still waiting:");
	if (book_.first(Side::Buy) == nullptr && book_.first(Side::Sell) == nullptr)
		p = put(p, "\n  none");
	end_line(p);
	for (Side side : {Side::Sell, Side::Buy})
		for (const Order *o = book_.first(side); o != nullptr; o = o->next)
			end_line(put_order(put(out_.room(), "  "), o->id, side,
			    o->qty, o->price));
}

// Takes the exchange through a file of commands, with or without a log. Each
// function that returns a bool returns false on failure, after printing why.
class Runner {
public:
	Runner(int in, int out, int limit) : in_(in), exchange_(out), limit_(limit) {}

	bool run(const char *log_name);

private:
	bool skip_saved();
	bool recover();
	bool run_input();
	bool run_command(char *line, std::int64_t line_no);
	bool add_command(const char *line);
	bool run_batch();
	bool confirm();

	Reader in_;
	Exchange exchange_;
	Log log_;			// not open if there is none
	int limit_;			// most commands to save at once
	std::int64_t read_no_ = 0;	// the last line read

	// commands read but not yet run, when there is a log
	struct {
		std::int64_t line_no;
		std::size_t start;	// where the command is in text_
	} batch_[MAX_BATCH];
	int batched_ = 0;
	Buffer text_;
	std::size_t text_len_ = 0;
};

// Read past the input lines that led to the saved commands, checking that
// they are the same commands.
bool Runner::skip_saved()
{
	Checksum sum = 0;
	char *line;
	Got got;
	while (read_no_ < log_.last_line()
	    && (got = in_.next(true, line)) != Got::End) {
		if (got == Got::Failed) {
			std::perror("input");
			return false;
		}
		read_no_++;
		if (is_command(line))
			sum = log_sum(sum, read_no_, line);
	}
	if (read_no_ != log_.last_line() || sum != log_.sum()) {
		std::fprintf(stderr, "%s: does not match the start of the input\n",
		    log_.name());
		return false;
	}
	return true;
}

bool Runner::run_command(char *line, std::int64_t line_no)
{
	if (exchange_.run(line, line_no))
		return true;
	std::fprintf(stderr, "line %" PRId64 ": out of memory\n", line_no);
	return false;
}

// Rebuild the book by running the saved commands again. Only the last batch
// can have crashed before its results were sent, so only its results are
// printed.
bool Runner::recover()
{
	const std::int64_t count = log_.count();
	if (count == 0)
		return true;
	std::fprintf(stderr, "%s: recovered %" PRId64 " commands, repeating "
	    "results of the last %" PRId64 "\n", log_.name(), count,
	    log_.last_batch());
	bool ok = true;
	for (std::int64_t i = 0; ok && i < count; i++) {
		exchange_.mute(i < count - log_.last_batch());
		std::int64_t line_no;
		char *command;
		ok = log_.next(line_no, command) && run_command(command, line_no);
	}
	exchange_.mute(false);
	return ok;
}

// send results on now
bool Runner::confirm()
{
	if (exchange_.flush())
		return true;
	std::perror("output");
	return false;
}

// save, run and confirm the batch
bool Runner::run_batch()
{
	for (int i = 0; i < batched_; i++)
		if (!log_.append(batch_[i].line_no, text_.data() + batch_[i].start,
		    i == batched_ - 1))
			return false;
	// nothing may run until all of it is saved
	for (int i = 0; i < batched_; i++)
		if (!run_command(text_.data() + batch_[i].start, batch_[i].line_no))
			return false;
	batched_ = 0;
	text_len_ = 0;
	return confirm();
}

// add a command to the batch
bool Runner::add_command(const char *line)
{
	const std::size_t size = std::strlen(line) + 1;
	if (!text_.grow(text_len_ + size, 65536)) {
		std::fprintf(stderr, "line %" PRId64 ": out of memory\n", read_no_);
		return false;
	}
	std::memcpy(text_.data() + text_len_, line, size);
	batch_[batched_++] = {read_no_, text_len_};
	text_len_ += size;
	return true;
}

// Run the rest of the input. With a log, each batch is whatever has arrived,
// up to limit_ commands and about BATCH_TEXT bytes: a command never waits for
// others to join it. Without one, each command runs as it is read. Either way,
// results are sent before waiting for more input.
bool Runner::run_input()
{
	bool idle = true;	// has everything read been run and confirmed?
	for (;;) {
		char *line;
		const Got got = in_.next(idle, line);
		const int why = errno;
		if (got == Got::Line) {
			read_no_++;
			if (!log_.is_open()) {
				if (!run_command(line, read_no_))
					return false;
				idle = false;
				continue;
			}
			if (is_command(line) && !add_command(line))
				return false;
			idle = batched_ == 0;
			if (batched_ < limit_ && text_len_ < BATCH_TEXT)
				continue;
		}
		if (batched_ > 0 ? !run_batch() : !confirm())
			return false;
		idle = true;
		if (got == Got::End)
			return true;
		if (got == Got::Failed) {
			std::fprintf(stderr, "input: %s\n", std::strerror(why));
			return false;
		}
	}
}

bool Runner::run(const char *log_name)
{
	bool ok = log_name == nullptr || (log_.open(log_name) && skip_saved()
	    && recover() && confirm());
	ok = ok && run_input();
	if (ok) {
		exchange_.print_waiting();
		ok = confirm();
	}
	if (!ok)
		exchange_.flush();	// results from before the failure
	return ok;
}

} // namespace

int main(int argc, char *argv[])
{
	const std::int64_t limit = argc == 4 ? parse_num(argv[3]) : MAX_BATCH;
	if (argc < 2 || argc > 4 || limit < 1 || limit > MAX_BATCH) {
		std::fprintf(stderr, "usage: %s file [log [batch]]\n"
		    "batch is the most commands to save at once, 1 to %d\n",
		    argv[0], MAX_BATCH);
		return 2;
	}
	const int fd = open(argv[1], O_RDONLY);
	if (fd < 0) {
		std::perror(argv[1]);
		return 1;
	}
	static Runner runner(fd, 1, static_cast<int>(limit));	// large for a stack
	return runner.run(argc > 2 ? argv[2] : nullptr) ? 0 : 1;
}
