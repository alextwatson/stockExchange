/* log.c - the event log: every command, saved on disk before it runs */

#ifndef __APPLE__		/* there it would hide F_FULLFSYNC */
#define _POSIX_C_SOURCE 200112L
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include "fmt.h"
#include "line.h"
#include "log.h"

#define HEADER "stockExchange log 2\n"

static int fail(l, why)
struct log *l;
char *why;
{
	fprintf(stderr, "%s: %s\n", l->name, why);
	return 0;
}

/* wait until everything written to fd is on the disk; returns 0 on failure */
static int force(fd)
int fd;
{
#ifdef F_FULLFSYNC
	/* on a Mac, fsync alone can leave data in the drive's own memory */
	if (fcntl(fd, F_FULLFSYNC) == 0)
		return 1;
	/* not every file system has it */
#endif
	return fsync(fd) == 0;
}

/* force the directory holding a new file, or the file could vanish */
static int force_dir(name)
char *name;
{
	char *dir, *slash;
	int fd, ok;

	if ((dir = (char *)malloc(strlen(name) + 2)) == NULL)
		return 0;
	strcpy(dir, name);
	if ((slash = strrchr(dir, '/')) != NULL)
		slash[1] = '\0';
	else
		strcpy(dir, ".");
	fd = open(dir, O_RDONLY);
	free(dir);
	if (fd < 0)
		return 0;
	ok = force(fd);
	close(fd);
	return ok;
}

/*
 * CRC-32 takes eight bytes at a time. crc_table[k][c] is what byte c adds when
 * k more bytes follow it in the same eight.
 */
static unsigned int crc_table[8][256];

static void crc_init()
{
	unsigned int c;
	int i, k;

	for (i = 0; i < 256; i++) {
		c = (unsigned int)i;
		for (k = 0; k < 8; k++)
			c = c & 1 ? c >> 1 ^ 0xedb88320U : c >> 1;
		crc_table[0][i] = c;
	}
	for (k = 1; k < 8; k++)
		for (i = 0; i < 256; i++) {
			c = crc_table[k - 1][i];
			crc_table[k][i] = c >> 8 ^ crc_table[0][c & 0xff];
		}
}

/* CRC-32 of the n bytes at s, continuing from sum */
static unsigned long crc(sum, s, n)
unsigned long sum;
char *s;
size_t n;
{
	unsigned char *p;
	unsigned int c;

	if (crc_table[0][1] == 0)
		crc_init();
	p = (unsigned char *)s;
	c = (unsigned int)sum ^ 0xffffffffU;
	for (; n >= 8; n -= 8, p += 8)
		c = crc_table[7][(c ^ p[0]) & 0xff]
		    ^ crc_table[6][(c >> 8 ^ p[1]) & 0xff]
		    ^ crc_table[5][(c >> 16 ^ p[2]) & 0xff]
		    ^ crc_table[4][(c >> 24 ^ p[3]) & 0xff]
		    ^ crc_table[3][p[4]] ^ crc_table[2][p[5]]
		    ^ crc_table[1][p[6]] ^ crc_table[0][p[7]];
	for (; n > 0; n--)
		c = c >> 8 ^ crc_table[0][(c ^ *p++) & 0xff];
	return c ^ 0xffffffffU;
}

unsigned long log_sum(sum, line_no, command)
unsigned long sum;
long line_no;
char *command;
{
	char num[FMT_MAX + 1], *p;

	p = fmt_num(num, line_no);
	*p++ = ' ';
	return crc(crc(sum, num, (size_t)(p - num)), command, strlen(command));
}

/* the checksum in a record: it covers the mark, but not earlier marks */
static unsigned long record_sum(sum, last)
unsigned long sum;
int last;
{
	return crc(sum, last ? "." : "+", (size_t)1);
}

/* split a record into its parts; returns 0 if it isn't one */
static int parse(rec, line_no, sum, last, command)
char *rec;
long *line_no;
unsigned long *sum;
int *last;
char **command;
{
	char *p;

	if (*rec < '1' || *rec > '9')
		return 0;
	*line_no = strtol(rec, &p, 10);
	if (*p++ != ' ')
		return 0;
	if (strspn(p, "0123456789abcdef") != 8 || p[8] != ' ')
		return 0;
	*sum = strtoul(p, (char **)NULL, 16);
	p += 9;
	if ((*p != '.' && *p != '+') || p[1] != ' ')
		return 0;
	*last = *p == '.';
	*command = p + 2;
	return 1;
}

/* cut the log to size bytes, for good */
static int cut(l, size)
struct log *l;
long size;
{
	if (ftruncate(l->in.fd, (off_t)size) != 0 || !force(l->in.fd))
		return fail(l, strerror(errno));
	l->size = size;
	return 1;
}

/*
 * Write n bytes at the end of the log and force them onto the disk. Reading
 * may have moved the file's position. Returns 0 on failure.
 */
static int append(l, s, n)
struct log *l;
char *s;
size_t n;
{
	ssize_t done;

	if (lseek(l->in.fd, (off_t)l->size, SEEK_SET) < 0)
		return 0;
	while (n > 0) {
		done = write(l->in.fd, s, n);
		if (done < 0 && errno == EINTR)
			continue;
		if (done <= 0)
			return 0;
		s += done;
		n -= done;
		l->size += (long)done;
	}
	return force(l->in.fd);
}

/* write the header of a new log */
static int start(l)
struct log *l;
{
	if (!cut(l, 0L))
		return 0;
	if (!append(l, HEADER, sizeof HEADER - 1) || !force_dir(l->name))
		return fail(l, strerror(errno));
	return 1;
}

/* go back to the first record; returns 0 on failure */
static int first_record(l)
struct log *l;
{
	reader_free(&l->in);
	return lseek(l->in.fd, (off_t)sizeof HEADER - 1, SEEK_SET) >= 0;
}

/*
 * Check every record, and drop a last batch that was cut short.
 *
 * A crash while a batch was being saved can leave any part of it missing, but
 * it cannot touch earlier batches. So if a batch ends after the bad place and
 * more follows it, that is damage of some other kind.
 */
static int check(l, size)
struct log *l;
long size;
{
	char *rec, *command, why[80];
	long pos;		/* where the next record starts */
	long good;		/* where the last whole batch ends */
	long count, line_no, prev;
	unsigned long sum, all;
	int got, last, bad;

	pos = good = sizeof HEADER - 1;
	count = prev = 0;	/* these run ahead of l during a batch */
	all = 0;
	bad = 0;
	while ((got = read_line(&l->in, 1, &rec)) == LINE_READ) {
		/* pos goes past size if the last newline is missing */
		pos += (long)strlen(rec) + 1;
		if (!parse(rec, &line_no, &sum, &last, &command)) {
			bad = 1;
			continue;
		}
		if (!bad) {
			all = log_sum(all, line_no, command);
			bad = pos > size || line_no <= prev
			    || sum != record_sum(all, last);
		}
		if (bad) {
			if (last && pos < size) {
				sprintf(why, "damaged after %ld commands",
				    l->count);
				return fail(l, why);
			}
			continue;
		}
		count++;
		prev = line_no;
		if (last) {
			l->last_batch = count - l->count;
			l->count = count;
			l->last_line = line_no;
			l->sum = all;
			good = pos;
		}
	}
	if (got == LINE_FAILED)
		return fail(l, strerror(errno));
	if (good < size) {
		fprintf(stderr, "%s: dropped an unfinished last batch\n",
		    l->name);
		return cut(l, good);
	}
	l->size = size;
	return 1;
}

int log_open(l, name)
struct log *l;
char *name;
{
	char head[sizeof HEADER];
	struct flock lock;
	struct stat st;
	ssize_t n;
	int fd, ok;

	l->is_open = 0;
	l->buf = NULL;
	l->len = l->cap = 0;
	l->size = 0;
	l->name = name;
	l->count = 0;
	l->last_batch = 0;
	l->last_line = 0;
	l->sum = 0;
	if ((fd = open(name, O_RDWR | O_CREAT, 0666)) < 0)
		return fail(l, strerror(errno));
	reader_init(&l->in, fd);
	l->is_open = 1;

	/* two exchanges writing one log would ruin it */
	memset(&lock, 0, sizeof lock);
	lock.l_type = F_WRLCK;
	lock.l_whence = SEEK_SET;
	if (fcntl(fd, F_SETLK, &lock) != 0)
		ok = fail(l, errno == EACCES || errno == EAGAIN
		    ? "in use by another exchange" : strerror(errno));
	else if (fstat(fd, &st) != 0)
		ok = fail(l, strerror(errno));
	else if (!S_ISREG(st.st_mode))
		ok = fail(l, "not a regular file");
	else {
		n = read(fd, head, sizeof HEADER - 1);
		if (n < 0)
			ok = fail(l, strerror(errno));
		else if (memcmp(head, HEADER, (size_t)n) != 0)
			ok = fail(l, "not an event log of this version");
		else if (n < (ssize_t)sizeof HEADER - 1)
			ok = start(l);	/* new, or cut short while new */
		else
			ok = check(l, (long)st.st_size);
	}
	if (ok && !first_record(l))
		ok = fail(l, strerror(errno));
	if (!ok)
		log_close(l);
	return ok;
}

int log_next(l, line_no, command)
struct log *l;
long *line_no;
char **command;
{
	char *rec;
	unsigned long sum;
	int got, last;

	if ((got = read_line(&l->in, 1, &rec)) == LINE_FAILED)
		return fail(l, strerror(errno));
	if (got == LINE_END || !parse(rec, line_no, &sum, &last, command))
		return fail(l, "changed while in use");
	return 1;
}

int log_append(l, line_no, command, last)
struct log *l;
long line_no;
char *command;
int last;
{
	static char hex[] = "0123456789abcdef";
	unsigned long sum;
	size_t n, need, cap;
	char *p;
	int i;

	/* a record is a number, a checksum, a mark, three spaces and a newline */
	n = strlen(command);
	need = l->len + FMT_MAX + 8 + 1 + 3 + 1 + n;
	if (need > l->cap) {
		for (cap = l->cap ? l->cap : 65536; cap < need; cap *= 2)
			;
		if ((p = (char *)realloc(l->buf, cap)) == NULL)
			return fail(l, strerror(errno));
		l->buf = p;
		l->cap = cap;
	}

	/* the checksum starts with the number and a space, as in the record */
	p = fmt_num(l->buf + l->len, line_no);
	*p++ = ' ';
	sum = crc(l->sum, l->buf + l->len, (size_t)(p - l->buf) - l->len);
	l->sum = crc(sum, command, n);
	sum = record_sum(l->sum, last);
	for (i = 28; i >= 0; i -= 4)
		*p++ = hex[sum >> i & 0xf];
	*p++ = ' ';
	*p++ = last ? '.' : '+';
	*p++ = ' ';
	memcpy(p, command, n);
	p += n;
	*p++ = '\n';
	l->len = (size_t)(p - l->buf);

	if (last) {
		n = l->len;
		l->len = 0;
		if (!append(l, l->buf, n))
			return fail(l, strerror(errno));
	}
	l->count++;
	l->last_line = line_no;
	return 1;
}

void log_close(l)
struct log *l;
{
	if (!l->is_open)
		return;
	reader_free(&l->in);
	close(l->in.fd);
	free(l->buf);
	l->buf = NULL;
	l->is_open = 0;
}
