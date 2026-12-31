// parts_test - writing text, reading lines, and logs that are damaged
//
// usage: parts_test [file], a name for its log, parts_test.tmp if none

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <vector>

#include "../src/fmt.hpp"
#include "../src/line.hpp"
#include "../src/log.hpp"
#include "../src/out.hpp"

namespace {

void require(bool ok, const char *what, int line)
{
	if (ok)
		return;
	std::printf("FAILED line %d: %s\n", line, what);
	std::exit(1);
}
#define REQUIRE(what) require((what), #what, __LINE__)

const char *file = "parts_test.tmp";

void write_file(const std::string &text)
{
	const int fd = open(file, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	REQUIRE(fd >= 0);
	REQUIRE(write(fd, text.data(), text.size())
	    == static_cast<ssize_t>(text.size()));
	REQUIRE(close(fd) == 0);
}

std::string read_file()
{
	const int fd = open(file, O_RDONLY);
	REQUIRE(fd >= 0);
	std::string text;
	char some[4096];
	ssize_t n;
	while ((n = read(fd, some, sizeof some)) > 0)
		text.append(some, static_cast<std::size_t>(n));
	close(fd);
	return text;
}

std::string text_of(const char *from, const char *to)
{
	return std::string(from, to);
}

void numbers()
{
	std::vector<std::int64_t> list = {0, INT64_MAX, INT64_MIN, INT64_MIN + 1};
	for (std::int64_t ten = 1; ten <= INT64_MAX / 10; ten *= 10)
		for (std::int64_t n : {ten - 1, ten, ten + 1, ten * 9})
			for (std::int64_t sign : {1, -1})
				list.push_back(n * sign);
	for (std::int64_t n : list) {
		char room[64];
		Text t(room, sizeof room);
		t.put_num(n);
		REQUIRE(t.whole());
		REQUIRE(text_of(room, t.end()) == std::to_string(n));
	}
	char room[FMT_MAX + 1];
	REQUIRE(std::string(room, fmt_num(room, UINT64_MAX))
	    == std::to_string(UINT64_MAX));
}

// it never writes past its room, however small that is
void text_fits()
{
	for (std::size_t size = 0; size <= 60; size++) {
		char room[80];
		std::memset(room, '~', sizeof room);
		Text t(room, size);
		t.put("order ").put_num(123456).put_char(':').put_text(" buy")
		    .put_num(-7).put(" shares");
		REQUIRE(t.end() >= room && t.end() <= room + size);
		for (std::size_t i = size; i < sizeof room; i++)
			REQUIRE(room[i] == '~');
		// after a part that did not fit comes nothing more
		const std::string all = "order 123456: buy-7 shares";
		REQUIRE(all.compare(0, static_cast<std::size_t>(t.end() - room),
		    room, static_cast<std::size_t>(t.end() - room)) == 0);
		REQUIRE(!t.whole() || text_of(room, t.end()) == all);
	}
	Writer *out = new Writer(-1);
	Text t = out->line();
	t.put_text(std::string(Writer::LINE + 1, 'x').c_str());
	out->done(t);
	REQUIRE(!out->flush());		// a line that is not whole is not sent
	delete out;
}

void buffer_grows()
{
	Buffer b;
	REQUIRE(b.grow(5, 4) && b.size() == 8);
	std::memcpy(b.data(), "kept", 5);
	REQUIRE(!b.grow(SIZE_MAX, 4) && !b.grow(SIZE_MAX / 2 + 2, 4));
	REQUIRE(b.size() == 8 && std::strcmp(b.data(), "kept") == 0);
	REQUIRE(b.grow(1000, 4) && std::strcmp(b.data(), "kept") == 0);
}

void lines_are_read()
{
	std::vector<std::string> want;
	std::string text;
	for (std::size_t n : {0U, 1U, 262143U, 262144U, 262145U, 3U, 700000U, 0U, 9U}) {
		std::string line(n, 'a');
		if (n == 9U)
			line[4] = '\0';
		text += line + "\n";
		if (n == 9U)
			line[4] = '\1';
		want.push_back(line);
	}
	want.push_back("the last");
	write_file(text + "the last");
	Reader in(open(file, O_RDONLY));
	char *line;
	for (const std::string &w : want) {
		REQUIRE(in.next(true, line) == Got::Line);
		REQUIRE(w == line);
	}
	REQUIRE(in.next(true, line) == Got::End);
	REQUIRE(in.next(true, line) == Got::End);
	Reader none;
	REQUIRE(none.next(true, line) == Got::Failed);
}

const std::vector<std::vector<std::string>> batches = {
	{"OPEN", "SELL 150 10.00"}, {"BUY 200 10.00"}, {"CANCEL 2", "CLOSE", "OPEN"}
};

// the commands that a log gives, or false if it is refused
bool commands_of(std::vector<std::string> &got)
{
	Log log;
	if (!log.open(file))
		return false;
	REQUIRE(log.is_open());
	const std::int64_t count = log.count();
	for (std::int64_t i = 0; i < count; i++) {
		std::int64_t line_no;
		char *command;
		REQUIRE(log.next(line_no, command));
		got.push_back(command);
	}
	return true;
}

// Whatever happens to a log, it gives the first batches as they were, or is
// refused and left alone. It never gives half a batch, or another command.
void one_damage(const std::string &text, bool may_refuse)
{
	write_file(text);
	std::vector<std::string> got;
	if (!commands_of(got)) {
		REQUIRE(may_refuse);
		REQUIRE(read_file() == text);
		return;
	}
	std::vector<std::string> want;
	bool found = got.empty();
	for (const auto &batch : batches) {
		want.insert(want.end(), batch.begin(), batch.end());
		found = found || got == want;
	}
	REQUIRE(found);
	// what is left is a good log, which goes on from there
	{
		Log log;
		REQUIRE(log.open(file));
		std::int64_t line_no;
		char *command;
		for (std::int64_t i = log.count(); i > 0; i--)
			REQUIRE(log.next(line_no, command));
		REQUIRE(log.append(log.last_line() + 1, "CANCEL 9", true));
	}
	got.push_back("CANCEL 9");
	std::vector<std::string> again;
	REQUIRE(commands_of(again) && again == got);
}

void damaged_logs()
{
	unlink(file);
	{
		Log log;
		REQUIRE(!log.append(1, "OPEN", true));	// before it is open
		REQUIRE(log.open(file) && log.count() == 0);
		std::int64_t line_no = 0;
		for (const auto &batch : batches)
			for (std::size_t i = 0; i < batch.size(); i++)
				REQUIRE(log.append(++line_no, batch[i].c_str(),
				    i + 1 == batch.size()));
		REQUIRE(log.count() == 6);
	}
	const std::string whole = read_file();
	std::vector<std::string> all;
	REQUIRE(commands_of(all) && all.size() == 6 && read_file() == whole);

	for (std::size_t n = 0; n < whole.size(); n++) {
		one_damage(whole.substr(0, n), false);	// cut short by a crash
		std::string text = whole;
		for (char c : {'\0', '\n', ' ', '9', static_cast<char>(text[n] ^ 1)}) {
			text[n] = c;
			if (text != whole)
				one_damage(text, true);
		}
		one_damage(whole.substr(0, n) + whole.substr(n + 1), true);
	}
	// good checksums, but the lines do not count up
	unlink(file);
	{
		Log log;
		REQUIRE(log.open(file));
		for (std::int64_t line_no : {5, 3, 6})
			REQUIRE(log.append(line_no, "OPEN", true));
	}
	std::vector<std::string> none;
	REQUIRE(!commands_of(none));

	one_damage(whole + "\n", true);
	one_damage(whole + whole.substr(20), true);	// all of it twice
	unlink(file);
}

} // namespace

int main(int argc, char *argv[])
{
	if (argc > 1)
		file = argv[1];
	numbers();
	text_fits();
	buffer_grows();
	lines_are_read();
	std::printf("now many messages about damaged logs, which are as they should be\n");
	std::fflush(stdout);
	damaged_logs();
	std::printf("ok text, lines and damaged logs\n");
	return 0;
}
