#!/bin/sh
# A batch must also end when its commands are long, or a file of long lines
# would need memory for all of them at once. Commands of a usual length must
# still be saved together.
# usage: tests/batch.sh path/to/stockExchange

bin=$1
dir=$(mktemp -d) || exit 1
trap 'rm -rf "$dir"' EXIT

fail() {
	echo "FAILED $1"
	exit 1
}

# saves name: how many times it saves while it runs the file name
saves() {
	"$bin" "$dir/$1" "$dir/$1.log" > "$dir/$1.out" || fail "$1"
	awk '$3 == "." { n++ } END { print n + 0 }' "$dir/$1.log"
}

# 40 lines of 200000 bytes: 8 MB, so at least 7 batches
awk 'BEGIN {
	for (s = "x"; length(s) < 200000; s = s s)
		;
	s = substr(s, 1, 200000)
	for (i = 0; i < 40; i++)
		print s
}' > "$dir/long"
n=$(saves long) || { echo "$n"; exit 1; }
[ "$n" -ge 7 ] || fail "8 MB of long lines were saved in $n batches"

awk 'BEGIN { for (i = 0; i < 50000; i++) print "BUY 1000000 1000.00" }' \
    > "$dir/short"
"$bin" "$dir/short" > "$dir/want" || fail "short without a log"
n=$(saves short) || { echo "$n"; exit 1; }
[ "$n" -le 2 ] || fail "50000 short commands were saved in $n batches"
cmp "$dir/want" "$dir/short.out" || fail "short with a log"
echo "ok batches of long and short commands"
