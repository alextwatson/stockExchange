// line.cpp - reading lines of any length

#include "line.hpp"

#include <cerrno>
#include <cstring>
#include <sys/select.h>
#include <unistd.h>

namespace {

constexpr std::size_t FIRST_SIZE = 262144;	// a large buffer means fewer reads

// would reading from fd return at once?
bool ready(int fd)
{
	if (fd >= FD_SETSIZE)
		return false;
	fd_set set;
	FD_ZERO(&set);
	FD_SET(fd, &set);
	timeval now{};
	return select(fd + 1, &set, nullptr, nullptr, &now) > 0;
}

} // namespace

void Reader::attach(int fd)
{
	close();
	fd_ = fd;
}

void Reader::close()
{
	if (fd_ >= 0)
		::close(fd_);
	fd_ = -1;
	restart();
}

void Reader::restart()
{
	start_ = seen_ = end_ = 0;
	at_end_ = false;
}

// read more into buf_, leaving room for a final '\0'; returns false on failure
bool Reader::fill()
{
	if (start_ > 0) {
		std::memmove(buf_.data(), buf_.data() + start_, end_ - start_);
		seen_ -= start_;
		end_ -= start_;
		start_ = 0;
	}
	if (!buf_.grow(end_ + 2, FIRST_SIZE))
		return false;
	ssize_t n;
	do
		n = read(fd_, buf_.data() + end_, buf_.size() - end_ - 1);
	while (n < 0 && errno == EINTR);
	if (n < 0)
		return false;
	if (n == 0)
		at_end_ = true;
	end_ += static_cast<std::size_t>(n);
	return true;
}

Got Reader::next(bool wait, char *&line)
{
	for (;;) {
		char *buf = buf_.data();
		if (seen_ < end_) {
			char *from = buf + seen_;
			auto *to = static_cast<char *>(
			    std::memchr(from, '\n', end_ - seen_));
			if (to == nullptr)
				to = buf + end_;
			// a zero byte would hide the rest; 1 is as invalid
			void *zero;
			while ((zero = std::memchr(from, '\0',
			    static_cast<std::size_t>(to - from))) != nullptr) {
				from = static_cast<char *>(zero);
				*from++ = '\1';
			}
			seen_ = static_cast<std::size_t>(to - buf);
		}
		if (seen_ < end_ || (at_end_ && start_ < end_)) {
			line = buf + start_;
			buf[seen_] = '\0';
			// the last line may have no newline to pass
			if (seen_ < end_)
				seen_++;
			start_ = seen_;
			return Got::Line;
		}
		if (at_end_)
			return Got::End;
		if (!wait && !ready(fd_))
			return Got::NotReady;
		if (!fill())
			return Got::Failed;
	}
}
