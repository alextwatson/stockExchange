/*
 * engine.c - the exchange for a web page. It is src/main.c itself, which the
 * page gives its commands a few at a time, in place of a file.
 */

#define main exchange_main
#include "../src/main.c"
#undef main

#define EXPORT(name) __attribute__((export_name(name)))

static char *input = NULL;	/* where the page writes commands */
static size_t input_size = 0;
static int started = 0;

/* room for size bytes of commands and a zero byte, or null if out of memory */
EXPORT("room") char *page_room(size)
size_t size;
{
	char *p;

	if (size + 1 > input_size) {
		if ((p = (char *)realloc(input, size + 1)) == NULL)
			return NULL;
		input = p;
		input_size = size + 1;
	}
	return input;
}

/* begin with an empty book, closed */
EXPORT("start") void page_start()
{
	if (started)
		book_free(&book);
	book_init(&book);
	out_init(&out, 1);
	line_no = 0;
	results = 0;
	started = 1;
}

/*
 * Run the lines in the first size bytes of the room, and send their results.
 * Returns 0 if out of memory, and then the exchange must start again.
 */
EXPORT("run") int page_run(size)
size_t size;
{
	char *line, *end, *stop, *p;
	int ok;

	ok = 1;
	stop = input + size;
	/* a zero byte would hide the rest of its line: see read_line */
	for (p = input; (p = (char *)memchr(p, '\0',
	    (size_t)(stop - p))) != NULL; )
		*p = '\001';
	for (line = input; ok && line < stop; line = end + 1) {
		end = (char *)memchr(line, '\n', (size_t)(stop - line));
		if (end == NULL)
			end = stop;
		*end = '\0';
		line_no++;
		ok = run_line(line);
	}
	return out_flush(&out) && ok;
}
