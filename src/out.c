/* out.c - sending results, many lines at a time */

#define _POSIX_C_SOURCE 200112L

#include <errno.h>
#include <sys/types.h>
#include <unistd.h>
#include "out.h"

void out_init(w, fd)
struct writer *w;
int fd;
{
	w->fd = fd;
	w->error = 0;
	w->len = 0;
}

int out_flush(w)
struct writer *w;
{
	size_t sent;
	ssize_t n;

	for (sent = 0; w->error == 0 && sent < w->len; sent += n) {
		n = write(w->fd, w->buf + sent, w->len - sent);
		if (n < 0) {
			if (errno != EINTR)
				w->error = errno;
			n = 0;
		}
	}
	w->len = 0;
	if (w->error != 0)
		errno = w->error;
	return w->error == 0;
}

char *out_room(w)
struct writer *w;
{
	if (w->len > OUT_SIZE - OUT_LINE)
		out_flush(w);
	return w->buf + w->len;
}
