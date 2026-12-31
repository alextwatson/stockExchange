// log.hpp - the event log: every command, saved on disk before it runs

#ifndef LOG_HPP
#define LOG_HPP

#include <cstddef>
#include <cstdint>

#include "fmt.hpp"
#include "line.hpp"

// The log is text. After a header line, each command is one record:
//
//	line-number checksum mark command
//
// Commands are saved in batches, and a batch runs only once all of it is on
// the disk. The mark is "." on the last command of a batch and "+" on the
// others. Each checksum also covers every command before it, so the last one
// vouches for the whole log.

using Checksum = std::uint32_t;

// the checksum of a list of commands, given that of all but the last
Checksum log_sum(Checksum sum, std::int64_t line_no, const char *command);

class Log {
public:
	Log() = default;
	Log(const Log &) = delete;
	Log &operator=(const Log &) = delete;

	// Open or create a log, check all of it, and get ready to read its first
	// command. A last batch cut short by a crash is removed, since none of it
	// ran. Returns false on failure, after printing why.
	bool open(const char *name);

	bool is_open() const { return in_.fd() >= 0; }

	// Read the next saved command, which may be changed and lasts until the
	// next call. Call this at most count() times, and never after append.
	// Returns false on failure, after printing why.
	bool next(std::int64_t &line_no, char *&command);

	// Add a command to the current batch. If last is true, finish the batch,
	// and return only once all of it is on the disk. Until then, none of it
	// may run. Returns false on failure, after printing why. The batch must
	// not be run then, and nothing more can be saved until the log is opened
	// again.
	bool append(std::int64_t line_no, const char *command, bool last);

	const char *name() const { return name_; }
	std::int64_t count() const { return count_; }
	std::int64_t last_batch() const { return last_batch_; }
	std::int64_t last_line() const { return last_line_; }
	Checksum sum() const { return sum_; }

private:
	bool fail(const char *why) const;
	bool cut(std::int64_t size);
	bool write_out(const char *s, std::size_t n);
	bool start();
	bool check(std::int64_t size);
	bool check_all();

	Reader in_;			// its file is also for writing
	Buffer buf_;			// the records of the current batch
	std::size_t len_ = 0;		// bytes in buf_
	std::int64_t size_ = 0;		// bytes in the file, all of them whole batches
	const char *name_ = "";
	std::int64_t count_ = 0;	// commands saved
	std::int64_t last_batch_ = 0;	// how many of them are in the last batch
	std::int64_t last_line_ = 0;	// input line of the last one, 0 if none
	Checksum sum_ = 0;		// log_sum of them all, 0 if none
	bool broken_ = false;		// did saving fail, so that it can't go on?
};

#endif
