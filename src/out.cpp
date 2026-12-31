// out.cpp - sending results, many lines at a time

#include "out.hpp"

#include <cerrno>
#include <unistd.h>

bool Writer::flush()
{
	for (std::size_t sent = 0; error_ == 0 && sent < len_; ) {
		const ssize_t n = write(fd_, buf_ + sent, len_ - sent);
		if (n > 0)
			sent += static_cast<std::size_t>(n);
		else if (n == 0)
			error_ = EIO;	// it would take nothing for ever
		else if (errno != EINTR)
			error_ = errno;
	}
	len_ = 0;
	if (error_ != 0)
		errno = error_;
	return error_ == 0;
}
