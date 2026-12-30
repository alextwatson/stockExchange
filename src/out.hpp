// out.hpp - sending results, many lines at a time

#ifndef OUT_HPP
#define OUT_HPP

#include <cstddef>

class Writer {
public:
	static constexpr std::size_t LINE = 256;	// the most to add at once

	explicit Writer(int fd) : fd_(fd) {}
	Writer(const Writer &) = delete;
	Writer &operator=(const Writer &) = delete;

	// Where to write up to LINE bytes. Then call done with their end. If the
	// buffer is full, what is in it is sent first.
	char *room()
	{
		if (len_ > SIZE - LINE)
			flush();
		return buf_ + len_;
	}
	void done(const char *end) { len_ = static_cast<std::size_t>(end - buf_); }

	// Send everything now. Returns false if anything so far could not be
	// sent, and sets errno to why.
	bool flush();

private:
	static constexpr std::size_t SIZE = 65536;	// held back before it is sent

	int fd_;
	int error_ = 0;			// errno of the first failure, 0 if none
	std::size_t len_ = 0;		// bytes in buf_
	char buf_[SIZE];
};

#endif
