// fmt.hpp - text in memory: writing numbers fast, and a buffer that grows

#ifndef FMT_HPP
#define FMT_HPP

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

// the most characters fmt_num can write
constexpr std::size_t FMT_MAX = 20;

// Write n at p, which needs room for FMT_MAX; returns where it ends. This is much
// faster than printf.
inline char *fmt_num(char *p, std::uint64_t n)
{
	static constexpr char pairs[] =
	    "00010203040506070809101112131415161718192021222324"
	    "25262728293031323334353637383940414243444546474849"
	    "50515253545556575859606162636465666768697071727374"
	    "75767778798081828384858687888990919293949596979899";

	// find the end first, and then write backwards from it
	std::uint64_t v = n;
	char *end = p + 1;
	for (std::uint64_t limit = 10; v >= limit; limit *= 10) {
		end++;
		if (limit > UINT64_MAX / 10)
			break;		// the next limit would not fit
	}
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

// A text that is being written into a room of fixed size. What does not fit is left
// out, and then it is not whole: it never writes past its room.
class Text {
public:
	Text(char *at, std::size_t room) : at_(at), end_(at + room) {}

	// words between quotes, whose length the compiler knows
	template <std::size_t N>
	Text &put(const char (&words)[N])
	{
		return put(words, N - 1);
	}
	Text &put(const char *s, std::size_t n)
	{
		if (fits(n)) {
			std::memcpy(at_, s, n);
			at_ += n;
		}
		return *this;
	}
	Text &put_text(const char *s) { return put(s, std::strlen(s)); }
	Text &put_char(char c)
	{
		if (fits(1))
			*at_++ = c;
		return *this;
	}
	Text &put_num(std::int64_t n)
	{
		if (n < 0)
			put_char('-');
		if (fits(FMT_MAX))
			at_ = fmt_num(at_, n < 0 ? 0 - static_cast<std::uint64_t>(n)
			    : static_cast<std::uint64_t>(n));
		return *this;
	}

	bool whole() const { return whole_; }
	const char *end() const { return at_; }

private:
	bool fits(std::size_t n)
	{
		if (static_cast<std::size_t>(end_ - at_) >= n)
			return true;
		whole_ = false;
		end_ = at_;	// nothing more after a part that did not fit
		return false;
	}

	char *at_;
	char *end_;
	bool whole_ = true;
};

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
		while (size < need) {
			if (size > SIZE_MAX / 2)
				return false;
			size *= 2;
		}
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
