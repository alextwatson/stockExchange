// line.hpp - reading lines of any length

#ifndef LINE_HPP
#define LINE_HPP

#include <cstddef>

#include "fmt.hpp"

enum class Got {
	Failed,			// errno says why
	End,			// no more lines
	Line,
	NotReady		// a whole line has not arrived yet
};

// Reads the lines of a file, which it closes at the end.
class Reader {
public:
	explicit Reader(int fd = -1) : fd_(fd) {}
	~Reader() { close(); }
	Reader(const Reader &) = delete;
	Reader &operator=(const Reader &) = delete;

	int fd() const { return fd_; }

	// read from another file, after closing this one
	void attach(int fd);
	void close();

	// forget what has been read, after the file's position was changed
	void restart();

	// Point line at the next line, without its newline. It may be changed,
	// and lasts until the next call. If wait is false, return NotReady rather
	// than wait for input to arrive.
	Got next(bool wait, char *&line);

private:
	bool fill();

	int fd_;
	Buffer buf_;
	std::size_t start_ = 0;		// where the next line starts in buf_
	std::size_t seen_ = 0;		// no newline from start_ up to here
	std::size_t end_ = 0;		// end of what has been read
	bool at_end_ = false;		// nothing left to read from fd_?
};

#endif
