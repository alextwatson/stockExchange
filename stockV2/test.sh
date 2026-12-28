#!/bin/sh
# Runs every test, all at the same time. Any files named are checked too.
cd "$(dirname "$0")" || exit 1
dir=$(mktemp -d) || exit 1
trap 'rm -rf "$dir"' EXIT
n=0
run() {
	n=$((n + 1))
	(JAVA_OPTS="-Xmx1g -Djava.util.concurrent.ForkJoinPool.common.parallelism=3" \
	    kotlinr -classpath build/tests.jar TestsKt "$@" >"$dir/$n" 2>&1 || touch "$dir/failed") &
}
run hand
run sequences
run auctions
run random "${RANDOM_RUNS:-1000000}"
[ $# -gt 0 ] && run file "$@"
wait
cat "$dir"/[0-9]*
[ ! -e "$dir/failed" ]
