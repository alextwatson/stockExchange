/* load.c - send live commands to the exchange at a steady rate, and time it */

#define _POSIX_C_SOURCE 200112L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char *text;		/* every command, one per line */
static size_t *ends;		/* where each command ends in text */
static long commands = 0;

static void die(what)
char *what;
{
	perror(what);
	exit(1);
}

/* seconds, from some fixed moment */
static double now()
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

/* read the commands, leaving out lines that get no reply */
static void load(name)
char *name;
{
	FILE *fp;
	char line[1024];
	size_t len, size, cap, slots;

	if ((fp = fopen(name, "r")) == NULL)
		die(name);
	size = cap = slots = 0;
	while (fgets(line, sizeof line, fp) != NULL) {
		len = strlen(line);
		if (line[len - 1] != '\n') {
			fprintf(stderr, "%s: line too long or cut off\n", name);
			exit(1);
		}
		if (strchr("#\n", line[strspn(line, " \t\r")]) != NULL)
			continue;
		if (size + len > cap) {
			cap = cap ? cap * 2 : 65536;
			if ((text = (char *)realloc(text, cap)) == NULL)
				die("memory");
		}
		if (commands == (long)slots) {
			slots = slots ? slots * 2 : 4096;
			ends = (size_t *)realloc(ends, slots * sizeof *ends);
			if (ends == NULL)
				die("memory");
		}
		memcpy(text + size, line, len);
		size += len;
		ends[commands++] = size;
	}
	fclose(fp);
	if (commands == 0) {
		fprintf(stderr, "%s: no commands\n", name);
		exit(1);
	}
}

/* send command i at start + i / rate, or as soon after as the pipe allows */
static void send_all(fd, start, rate)
int fd;
double start, rate;
{
	size_t sent, end;
	ssize_t n;
	long due;

	sent = 0;
	while (sent < ends[commands - 1]) {
		due = (long)((now() - start) * rate) + 1;
		if (due < 1)
			continue;
		end = ends[(due < commands ? due : commands) - 1];
		while (sent < end) {
			if ((n = write(fd, text + sent, end - sent)) < 0)
				die("send");
			sent += n;
		}
	}
}

/*
 * Is this the first line of a command's results? An immediate order can be
 * followed by the cancelling of its own unfilled shares. That can't be mistaken
 * for a CANCEL, which would be rejected as the order isn't waiting.
 */
static int is_reply(line)
char *line;
{
	static long immediate = 0;	/* the latest order, if immediate */
	long id;

	if (*line != '#' || (line = strchr(line, ' ')) == NULL)
		return 0;
	line++;
	if (*line == ' ' || strcmp(line, "market open") == 0)
		return 0;
	if (sscanf(line, "cancelled order %ld", &id) == 1 && id == immediate)
		return 0;
	immediate = 0;
	if (sscanf(line, "order %ld", &id) == 1
	    && strstr(line, " immediate") != NULL)
		immediate = id;
	return 1;
}

/* time every reply; returns when the last one came */
static double receive_all(fd, start, rate, wait)
int fd;
double start, rate, *wait;
{
	static char buf[65536], line[256];
	double t, last;
	size_t len;
	ssize_t n, i;
	long got;

	got = 0;
	len = 0;
	last = start;
	while ((n = read(fd, buf, sizeof buf)) > 0) {
		t = now();
		for (i = 0; i < n; i++) {
			if (buf[i] != '\n') {
				if (len < sizeof line - 1)
					line[len++] = buf[i];
				continue;
			}
			line[len] = '\0';
			len = 0;
			if (!is_reply(line))
				continue;
			if (got < commands)
				wait[got] = t - (start + got / rate);
			got++;
			last = t;
		}
	}
	if (n < 0)
		die("receive");
	if (got != commands) {
		fprintf(stderr, "%ld commands but %ld replies\n", commands, got);
		exit(1);
	}
	return last;
}

static int compare(a, b)
double *a, *b;
{
	return *a < *b ? -1 : *a > *b;
}

int main(argc, argv)
int argc;
char *argv[];
{
	int in[2], out[2], status, i;
	double rate, start, last, *wait_time;
	pid_t exchange, sender;
	static double part[] = { 0.5, 0.9, 0.99, 0.999, 1.0 };
	static char *name[] = { "p50", "p90", "p99", "p99.9", "max" };

	if (argc < 4 || argc > 6 || (rate = atof(argv[3])) <= 0) {
		fprintf(stderr, "usage: %s exchange file rate [log [batch]]\n"
		    "rate is in commands per second\n", argv[0]);
		return 2;
	}
	load(argv[2]);
	wait_time = (double *)malloc(commands * sizeof *wait_time);
	if (wait_time == NULL)
		die("memory");
	if (pipe(in) != 0 || pipe(out) != 0)
		die("pipe");

	if ((exchange = fork()) < 0)
		die("fork");
	if (exchange == 0) {
		dup2(in[0], 0);
		dup2(out[1], 1);
		close(in[0]);
		close(in[1]);
		close(out[0]);
		close(out[1]);
		argv[2] = argv[1];
		argv[3] = "/dev/stdin";
		execv(argv[1], argv + 2);
		die(argv[1]);
	}
	close(in[0]);
	close(out[1]);
	start = now() + 0.2;	/* time for the exchange to start */
	if ((sender = fork()) < 0)
		die("fork");
	if (sender == 0) {
		close(out[0]);
		send_all(in[1], start, rate);
		_exit(0);
	}
	close(in[1]);

	last = receive_all(out[0], start, rate, wait_time);
	waitpid(sender, &status, 0);
	waitpid(exchange, &status, 0);
	if (status != 0) {
		fprintf(stderr, "the exchange failed\n");
		return 1;
	}
	qsort(wait_time, (size_t)commands, sizeof *wait_time, compare);
	printf("%.0f/s asked, %.0f/s done, ms:", rate,
	    commands / (last - start));
	for (i = 0; i < 5; i++)
		printf("  %s %.3f", name[i],
		    wait_time[(long)(part[i] * (commands - 1))] * 1000);
	printf("\n");
	return 0;
}
