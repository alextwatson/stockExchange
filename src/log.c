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

/* CRC-32 of s, continuing from sum */
static unsigned long crc(sum, s)
unsigned long sum;
char *s;
{
	int i;

	sum ^= 0xffffffffUL;
	for (; *s != '\0'; s++) {
		sum ^= (unsigned char)*s;
		for (i = 0; i < 8; i++)
			sum = sum & 1 ? sum >> 1 ^ 0xedb88320UL : sum >> 1;
	}
	return sum ^ 0xffffffffUL;
}

unsigned long log_sum(sum, line_no, command)
unsigned long sum;
long line_no;
char *command;
{
	char num[32];

	sprintf(num, "%ld ", line_no);
	return crc(crc(sum, num), command);
}

/* the checksum in a record: it covers the mark, but not earlier marks */
static unsigned long record_sum(sum, last)
unsigned long sum;
int last;
{
	return crc(sum, last ? "." : "+");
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
	if (ftruncate(fileno(l->fp), (off_t)size) != 0
	    || !force(fileno(l->fp)))
		return fail(l, strerror(errno));
	return 1;
}

/* write the header of a new log */
static int start(l)
struct log *l;
{
	if (!cut(l, 0L))
		return 0;
	if (fseek(l->fp, 0L, SEEK_SET) != 0 || fputs(HEADER, l->fp) == EOF
	    || fflush(l->fp) == EOF || !force(fileno(l->fp)) || !force_dir(l->name))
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

	l->fp = NULL;
	l->name = name;
	l->count = 0;
	l->last_batch = 0;
	l->last_line = 0;
	l->sum = 0;
	if ((fd = open(name, O_RDWR | O_CREAT, 0666)) < 0)
		return fail(l, strerror(errno));
	reader_init(&l->in, fd);
	if ((l->fp = fdopen(fd, "r+")) == NULL) {
		close(fd);
		return fail(l, strerror(errno));
	}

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
	l->sum = log_sum(l->sum, line_no, command);
	/* reading moved the file's position */
	if (fseek(l->fp, 0L, SEEK_END) != 0
	    || fprintf(l->fp, "%ld %08lx %c %s\n", line_no,
	    record_sum(l->sum, last), last ? '.' : '+', command) < 0
	    || (last && (fflush(l->fp) == EOF || !force(fileno(l->fp)))))
		return fail(l, strerror(errno));
	l->count++;
	l->last_line = line_no;
	return 1;
}

void log_close(l)
struct log *l;
{
	if (l->fp == NULL)
		return;
	reader_free(&l->in);
	fclose(l->fp);
	l->fp = NULL;
}
