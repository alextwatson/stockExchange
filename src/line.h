/* line.h - reading lines of any length */

#ifndef LINE_H
#define LINE_H

#include <stddef.h>

struct reader {
	int fd;
	char *buf;
	size_t cap;		/* size of buf */
	size_t start;		/* where the next line starts in buf */
	size_t seen;		/* no newline from start up to here */
	size_t end;		/* end of what has been read */
	int at_end;		/* nothing left to read from fd? */
};

/* what read_line returns */
#define LINE_FAILED (-1)	/* errno says why */
#define LINE_END 0		/* no more lines */
#define LINE_READ 1
#define LINE_NOT_READY 2	/* a whole line has not arrived yet */

/* void reader_init(struct reader *r, int fd) */
void reader_init();

/* void reader_free(struct reader *r), which leaves fd open */
void reader_free();

/*
 * int read_line(struct reader *r, int wait, char **line)
 *
 * Point *line at the next line, without its newline. It may be changed, and
 * lasts until the next call. If wait is 0, return LINE_NOT_READY rather than
 * wait for input to arrive.
 */
int read_line();

#endif
