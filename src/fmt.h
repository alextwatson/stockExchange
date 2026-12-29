/* fmt.h - writing numbers into a buffer, much faster than printf does */

#ifndef FMT_H
#define FMT_H

#include <limits.h>

/* the most characters fmt_num can write */
#define FMT_MAX 20

/* write n, which must not be negative, at p; returns where it ends */
static char *fmt_num(p, n)
char *p;
long n;
{
	static char pairs[] =
	    "00010203040506070809101112131415161718192021222324"
	    "25262728293031323334353637383940414243444546474849"
	    "50515253545556575859606162636465666768697071727374"
	    "75767778798081828384858687888990919293949596979899";
	char *end, *two;
	unsigned long v, limit;

	/* find the end first, and then write backwards from it */
	v = (unsigned long)n;
	end = p + 1;
	for (limit = 10; v >= limit; limit *= 10) {
		end++;
		if (limit > ULONG_MAX / 10)
			break;		/* the next limit would not fit */
	}
	p = end;
	while (v >= 100) {
		two = pairs + v % 100 * 2;
		v /= 100;
		*--p = two[1];
		*--p = two[0];
	}
	if (v >= 10) {
		*--p = pairs[v * 2 + 1];
		*--p = pairs[v * 2];
	} else
		*--p = (char)('0' + v);
	return end;
}

#endif
