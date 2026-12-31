// fmt.hpp - text in memory: writing numbers fast, and a buffer that grows

#ifndef FMT_HPP
#define FMT_HPP

#include <cstddef>
#include <cstdint>
#include <cstdlib>

// the most characters fmt_num can write
constexpr std::size_t FMT_MAX = 20;

// Write n, which must not be negative, at p; returns where it ends. This is
// much faster than printf.
inline char *fmt_num(char *p, std::int64_t n)
{
	static constexpr char pairs[] =
	    "00010203040506070809101112131415161718192021222324"
	    "25262728293031323334353637383940414243444546474849"
	    "50515253545556575859606162636465666768697071727374"
	    "75767778798081828384858687888990919293949596979899";

	// find the end first, and then write backwards from it
	auto v = static_cast<std::uint64_t>(n);
	char *end = p + 1;
	for (std::uint64_t limit = 10; v >= limit; limit *= 10)
		end++;		// the last limit, 10^19, still fits
	p = end;
	while (v >= 100) {
		const char *two = pairs + v % 100 * 2;
		v /= 100;
		*--p = two[1];
		*--p = two[0];
	}
	if (v >= 10) {
		*--p = pairs[v * 2 + 1];
		*--p = pairs[v * 2];
	} else
		*--p = static_cast<char>('0' + v);
	return end;
}

// Memory that grows and frees itself. Unlike std::vector, it says when there is
// no more, without an exception.
class Buffer {
public:
	Buffer() = default;
	~Buffer() { std::free(data_); }
	Buffer(const Buffer &) = delete;
	Buffer &operator=(const Buffer &) = delete;

	char *data() const { return data_; }
	std::size_t size() const { return size_; }

	// Make room for need bytes, by doubling, and at least first. Returns false
	// if out of memory, and then nothing has changed.
	bool grow(std::size_t need, std::size_t first)
	{
		if (need <= size_)
			return true;
		std::size_t size = size_ != 0 ? size_ : first;
		while (size < need)
			size *= 2;
		void *p = std::realloc(data_, size);
		if (p == nullptr)
			return false;
		data_ = static_cast<char *>(p);
		size_ = size;
		return true;
	}

private:
	char *data_ = nullptr;
	std::size_t size_ = 0;
};

#endif
