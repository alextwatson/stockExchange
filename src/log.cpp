// log.cpp - the event log: every command, saved on disk before it runs

#include "log.hpp"

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr char HEADER[] = "stockExchange log 2\n";
constexpr std::size_t HEADER_SIZE = sizeof HEADER - 1;

// Read up to n bytes, fewer only at the end of the file. A single read may give
// fewer at any time. Returns how many, or -1 on failure.
ssize_t read_all(int fd, char *s, std::size_t n)
{
	std::size_t got = 0;
	while (got < n) {
		const ssize_t more = read(fd, s + got, n - got);
		if (more < 0 && errno == EINTR)
			continue;
		if (more < 0)
			return -1;
		if (more == 0)
			break;
		got += static_cast<std::size_t>(more);
	}
	return static_cast<ssize_t>(got);
}

// wait until everything written to fd is on the disk; returns false on failure
bool force(int fd)
{
#ifdef F_FULLFSYNC
	// on a Mac, fsync alone can leave data in the drive's own memory
	if (fcntl(fd, F_FULLFSYNC) == 0)
		return true;
	// not every file system has it
#endif
	return fsync(fd) == 0;
}

// force the directory holding a new file, or the file could vanish
bool force_dir(const char *name)
{
	const char *slash = std::strrchr(name, '/');
	const std::size_t n =
	    slash != nullptr ? static_cast<std::size_t>(slash - name) + 1 : 0;
	Buffer dir;
	if (!dir.grow(n + 2, 256))
		return false;
	if (n == 0)
		std::strcpy(dir.data(), ".");
	else {
		std::memcpy(dir.data(), name, n);
		dir.data()[n] = '\0';
	}
	const int fd = ::open(dir.data(), O_RDONLY);
	if (fd < 0)
		return false;
	const bool ok = force(fd);
	close(fd);
	return ok;
}

// CRC-32 takes eight bytes at a time. at[k][c] is what byte c adds when k more
// bytes follow it in the same eight. The compiler fills it in.
struct CrcTable {
	std::uint32_t at[8][256];

	constexpr CrcTable() : at()
	{
		for (std::uint32_t i = 0; i < 256; i++) {
			std::uint32_t c = i;
			for (int k = 0; k < 8; k++)
				c = c & 1 ? c >> 1 ^ 0xedb88320U : c >> 1;
			at[0][i] = c;
		}
		for (int k = 1; k < 8; k++)
			for (int i = 0; i < 256; i++) {
				const std::uint32_t c = at[k - 1][i];
				at[k][i] = c >> 8 ^ at[0][c & 0xff];
			}
	}
};
constexpr CrcTable crc_table;

// CRC-32 of the n bytes at s, continuing from sum
Checksum crc(Checksum sum, const char *s, std::size_t n)
{
	const auto &t = crc_table.at;
	auto *p = reinterpret_cast<const unsigned char *>(s);
	std::uint32_t c = sum ^ 0xffffffffU;
	for (; n >= 8; n -= 8, p += 8)
		c = t[7][(c ^ p[0]) & 0xff] ^ t[6][(c >> 8 ^ p[1]) & 0xff]
		    ^ t[5][(c >> 16 ^ p[2]) & 0xff] ^ t[4][(c >> 24 ^ p[3]) & 0xff]
		    ^ t[3][p[4]] ^ t[2][p[5]] ^ t[1][p[6]] ^ t[0][p[7]];
	for (; n > 0; n--)
		c = c >> 8 ^ t[0][(c ^ *p++) & 0xff];
	return c ^ 0xffffffffU;
}

// the checksum in a record: it covers the mark, but not earlier marks
Checksum record_sum(Checksum sum, bool last)
{
	return crc(sum, last ? "." : "+", 1);
}

struct Record {
	std::int64_t line_no;
	Checksum sum;
	bool last;
	char *command;
};

// split a record into its parts; returns false if it isn't one
bool parse(char *text, Record &r)
{
	if (*text < '1' || *text > '9')
		return false;
	char *p;
	r.line_no = std::strtoll(text, &p, 10);
	if (*p++ != ' ')
		return false;
	if (std::strspn(p, "0123456789abcdef") != 8 || p[8] != ' ')
		return false;
	r.sum = static_cast<Checksum>(std::strtoul(p, nullptr, 16));
	p += 9;
	if ((*p != '.' && *p != '+') || p[1] != ' ')
		return false;
	r.last = *p == '.';
	r.command = p + 2;
	return true;
}

} // namespace

Checksum log_sum(Checksum sum, std::int64_t line_no, const char *command)
{
	char num[FMT_MAX + 1];
	char *p = fmt_num(num, static_cast<std::uint64_t>(line_no));
	*p++ = ' ';
	return crc(crc(sum, num, static_cast<std::size_t>(p - num)), command,
	    std::strlen(command));
}

bool Log::fail(const char *why) const
{
	std::fprintf(stderr, "%s: %s\n", name_, why);
	return false;
}

// cut the log to size bytes, for good
bool Log::cut(std::int64_t size)
{
	if (ftruncate(in_.fd(), static_cast<off_t>(size)) != 0 || !force(in_.fd()))
		return fail(std::strerror(errno));
	size_ = size;
	return true;
}

// Write n bytes at the end of the log and force them onto the disk. Reading
// may have moved the file's position. Returns false on failure.
bool Log::write_out(const char *s, std::size_t n)
{
	if (lseek(in_.fd(), static_cast<off_t>(size_), SEEK_SET) < 0)
		return false;
	while (n > 0) {
		const ssize_t done = write(in_.fd(), s, n);
		if (done < 0 && errno == EINTR)
			continue;
		if (done == 0)
			errno = EIO;	// it would take nothing for ever
		if (done <= 0)
			return false;
		s += done;
		n -= static_cast<std::size_t>(done);
		size_ += done;
	}
	return force(in_.fd());
}

// write the header of a new log
bool Log::start()
{
	if (!cut(0))
		return false;
	if (!write_out(HEADER, HEADER_SIZE) || !force_dir(name_))
		return fail(std::strerror(errno));
	return true;
}

// Check every record, and drop a last batch that was cut short.
//
// A crash while a batch was being saved can leave any part of it missing, but
// it cannot touch earlier batches. So if a batch ends after the bad place and
// more follows it, that is damage of some other kind.
bool Log::check(std::int64_t size)
{
	std::int64_t pos = HEADER_SIZE;		// where the next record starts
	std::int64_t good = HEADER_SIZE;	// where the last whole batch ends
	std::int64_t count = 0, prev = 0;	// these run ahead during a batch
	Checksum all = 0;
	bool bad = false;
	char *text;
	Got got;

	while ((got = in_.next(true, text)) == Got::Line) {
		// pos goes past size if the last newline is missing
		pos += static_cast<std::int64_t>(std::strlen(text)) + 1;
		Record r;
		if (!parse(text, r)) {
			bad = true;
			continue;
		}
		if (!bad) {
			all = log_sum(all, r.line_no, r.command);
			bad = pos > size || r.line_no <= prev
			    || r.sum != record_sum(all, r.last);
		}
		if (bad) {
			if (r.last && pos < size) {
				char why[80];
				std::snprintf(why, sizeof why,
				    "damaged after %" PRId64 " commands", count_);
				return fail(why);
			}
			continue;
		}
		count++;
		prev = r.line_no;
		if (r.last) {
			last_batch_ = count - count_;
			count_ = count;
			last_line_ = r.line_no;
			sum_ = all;
			good = pos;
		}
	}
	if (got == Got::Failed)
		return fail(std::strerror(errno));
	if (good < size) {
		std::fprintf(stderr, "%s: dropped an unfinished last batch\n",
		    name_);
		return cut(good);
	}
	size_ = size;
	return true;
}

// lock and check the file, and go to its first record
bool Log::check_all()
{
	const int fd = in_.fd();

	// two exchanges writing one log would ruin it
	struct flock lock{};
	lock.l_type = F_WRLCK;
	lock.l_whence = SEEK_SET;
	if (fcntl(fd, F_SETLK, &lock) != 0)
		return fail(errno == EACCES || errno == EAGAIN
		    ? "in use by another exchange" : std::strerror(errno));
	struct stat st;
	if (fstat(fd, &st) != 0)
		return fail(std::strerror(errno));
	if (!S_ISREG(st.st_mode))
		return fail("not a regular file");

	char head[HEADER_SIZE];
	const ssize_t n = read_all(fd, head, HEADER_SIZE);
	if (n < 0)
		return fail(std::strerror(errno));
	if (std::memcmp(head, HEADER, static_cast<std::size_t>(n)) != 0)
		return fail("not an event log of this version");
	// A new log is emptied, so the size of the file must say too that it is new,
	// or was cut short then.
	const bool is_new = n < static_cast<ssize_t>(HEADER_SIZE);
	if (is_new && st.st_size != n)
		return fail("changed while in use");
	if (!(is_new ? start() : check(st.st_size)))
		return false;

	in_.restart();
	if (lseek(fd, static_cast<off_t>(HEADER_SIZE), SEEK_SET) < 0)
		return fail(std::strerror(errno));
	return true;
}

bool Log::open(const char *name)
{
	name_ = name;
	len_ = 0;
	size_ = count_ = last_batch_ = last_line_ = 0;
	sum_ = 0;
	broken_ = false;
	const int fd = ::open(name, O_RDWR | O_CREAT, 0666);
	if (fd < 0)
		return fail(std::strerror(errno));
	in_.attach(fd);
	if (check_all())
		return true;
	in_.close();
	return false;
}

bool Log::next(std::int64_t &line_no, char *&command)
{
	char *text;
	const Got got = in_.next(true, text);
	if (got == Got::Failed)
		return fail(std::strerror(errno));
	Record r;
	if (got == Got::End || !parse(text, r))
		return fail("changed while in use");
	line_no = r.line_no;
	command = r.command;
	return true;
}

bool Log::append(std::int64_t line_no, const char *command, bool last)
{
	if (!is_open())
		return fail("the log is not open");
	if (broken_)
		return fail("saving failed before, so nothing more is saved");
	broken_ = true;		// until all went well

	// a record is a number, a checksum, a mark, three spaces and a newline
	const std::size_t n = std::strlen(command);
	if (!buf_.grow(len_ + FMT_MAX + 8 + 1 + 3 + 1 + n, 65536))
		return fail(std::strerror(errno));

	// the checksum starts with the number and a space, as in the record
	char *const record = buf_.data() + len_;
	char *p = fmt_num(record, static_cast<std::uint64_t>(line_no));
	*p++ = ' ';
	sum_ = crc(crc(sum_, record, static_cast<std::size_t>(p - record)),
	    command, n);
	const Checksum sum = record_sum(sum_, last);
	for (int i = 28; i >= 0; i -= 4)
		*p++ = "0123456789abcdef"[sum >> i & 0xf];
	*p++ = ' ';
	*p++ = last ? '.' : '+';
	*p++ = ' ';
	std::memcpy(p, command, n);
	p += n;
	*p++ = '\n';
	len_ = static_cast<std::size_t>(p - buf_.data());

	if (last) {
		const std::size_t all = len_;
		len_ = 0;
		if (!write_out(buf_.data(), all))
			return fail(std::strerror(errno));
	}
	count_++;
	last_line_ = line_no;
	broken_ = false;
	return true;
}
