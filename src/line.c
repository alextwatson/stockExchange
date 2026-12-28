/* line.c - reading lines of any length */

#define _POSIX_C_SOURCE 200112L

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/types.h>
#include <unistd.h>
#include "line.h"

void reader_init(r, fd)
struct reader *r;
int fd;
{
	r->fd = fd;
	r->buf = NULL;
	r->cap = r->start = r->seen = r->end = 0;
	r->at_end = 0;
}

void reader_free(r)
struct reader *r;
{
	free(r->buf);
	reader_init(r, r->fd);
}

/* would reading from fd return at once? */
static int ready(fd)
int fd;
{
	fd_set set;
	struct timeval now;

	if (fd >= FD_SETSIZE)
		return 0;
	FD_ZERO(&set);
	FD_SET(fd, &set);
	now.tv_sec = 0;
	now.tv_usec = 0;
	return select(fd + 1, &set, (fd_set *)NULL, (fd_set *)NULL, &now) > 0;
}

/* read more into buf, leaving room for a final '\0'; returns 0 on failure */
static int fill(r)
struct reader *r;
{
	char *p;
	size_t cap;
	ssize_t n;

	if (r->start > 0) {
		memmove(r->buf, r->buf + r->start, r->end - r->start);
		r->seen -= r->start;
		r->end -= r->start;
		r->start = 0;
	}
	if (r->end + 1 >= r->cap) {
		cap = r->cap ? r->cap * 2 : 8192;
		if ((p = (char *)realloc(r->buf, cap)) == NULL)
			return 0;
		r->buf = p;
		r->cap = cap;
	}
	do
		n = read(r->fd, r->buf + r->end, r->cap - r->end - 1);
	while (n < 0 && errno == EINTR);
	if (n < 0)
		return 0;
	if (n == 0)
		r->at_end = 1;
	r->end += n;
	return 1;
}

int read_line(r, wait, line)
struct reader *r;
int wait;
char **line;
{
	for (;;) {
		for (; r->seen < r->end; r->seen++) {
			if (r->buf[r->seen] == '\n')
				break;
			/* a zero byte would hide the rest; 1 is as invalid */
			if (r->buf[r->seen] == '\0')
				r->buf[r->seen] = '\001';
		}
		if (r->seen < r->end || (r->at_end && r->start < r->end)) {
			*line = r->buf + r->start;
			r->buf[r->seen] = '\0';
			/* the last line may have no newline to pass */
			if (r->seen < r->end)
				r->seen++;
			r->start = r->seen;
			return LINE_READ;
		}
		if (r->at_end)
			return LINE_END;
		if (!wait && !ready(r->fd))
			return LINE_NOT_READY;
		if (!fill(r))
			return LINE_FAILED;
	}
}
