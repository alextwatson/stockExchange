/* out.h - sending results, many lines at a time */

#ifndef OUT_H
#define OUT_H

#include <stddef.h>

#define OUT_SIZE 65536		/* bytes held back before they are sent */
#define OUT_LINE 256		/* the most that can be added at once */

struct writer {
	int fd;
	int error;		/* errno of the first failure, 0 if none */
	size_t len;		/* bytes in buf */
	char buf[OUT_SIZE];
};

/* As in book.h, callers must pass exactly these types. */

/* void out_init(struct writer *w, int fd) */
void out_init();

/*
 * char *out_room(struct writer *w)
 *
 * Where to write up to OUT_LINE bytes. Then call out_done with their end. If
 * the buffer is full, what is in it is sent first.
 */
char *out_room();

/* void out_done(struct writer *w, char *end) */
#define out_done(w, end) ((w)->len = (size_t)((end) - (w)->buf))

/*
 * int out_flush(struct writer *w)
 *
 * Send everything now. Returns 0 if anything so far could not be sent, and
 * sets errno to why.
 */
int out_flush();

#endif
