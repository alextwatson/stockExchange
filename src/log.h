/* log.h - the event log: every command, saved on disk before it runs */

#ifndef LOG_H
#define LOG_H

#include <stddef.h>
#include "line.h"

/*
 * The log is text. After a header line, each command is one record:
 *
 *	line-number checksum mark command
 *
 * Commands are saved in batches, and a batch runs only once all of it is on
 * the disk. The mark is "." on the last command of a batch and "+" on the
 * others. Each checksum also covers every command before it, so the last one
 * vouches for the whole log.
 */

struct log {
	int is_open;
	struct reader in;	/* for reading; in.fd is also for writing */
	char *buf;		/* the records of the current batch */
	size_t len;		/* bytes in buf */
	size_t cap;		/* size of buf */
	long size;		/* bytes in the file, all of them whole batches */
	char *name;
	long count;		/* commands saved */
	long last_batch;	/* how many of them are in the last batch */
	long last_line;		/* input line of the last one, 0 if none */
	unsigned long sum;	/* log_sum of them all, 0 if none */
};

/* As in book.h, callers must pass exactly these types. */

/*
 * int log_open(struct log *l, char *name)
 *
 * Open or create a log, check all of it, and get ready to read its first
 * command. A last batch cut short by a crash is removed, since none of it
 * ran. Returns 0 on failure, after printing why.
 */
int log_open();

/*
 * int log_next(struct log *l, long *line_no, char **command)
 *
 * Read the next saved command, which may be changed and lasts until the next
 * call. Call this at most l->count times, and never after log_append.
 * Returns 0 on failure, after printing why.
 */
int log_next();

/*
 * int log_append(struct log *l, long line_no, char *command, int last)
 *
 * Add a command to the current batch. If last is 1, finish the batch, and
 * return only once all of it is on the disk. Until then, none of it may run.
 * Returns 0 on failure, after printing why. The batch must not be run then,
 * and nothing more can be saved until the log is opened again.
 */
int log_append();

/*
 * unsigned long log_sum(unsigned long sum, long line_no, char *command)
 *
 * The checksum of a list of commands, given that of all but the last.
 */
unsigned long log_sum();

/* void log_close(struct log *l), which is harmless if l never opened */
void log_close();

#endif
