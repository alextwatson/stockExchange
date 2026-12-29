#!/bin/sh
# Crash after saving each command, and partway through the next, then recover.
# usage: tests/recover.sh path/to/stockExchange batch

bin=$1
batch=$2
dir=$(mktemp -d) || exit 1
trap 'rm -rf "$dir"' EXIT

fail() {
	echo "FAILED batches of $batch, $1"
	exit 1
}

# crash_test input dir
crash_test() {
	t=$1
	dir=$2
	mkdir "$dir"
	want=${t%.txt}.out
	rm -f "$dir/full"
	"$bin" "$t" "$dir/full" "$batch" | diff "$want" - ||
	    fail "$t with a log"

	n=1		# lines of the log that survive, header included
	total=$(wc -l < "$dir/full")
	while [ "$n" -le "$total" ]; do
		# Input lines from first to last led to the last whole batch.
		# Results from before first were surely confirmed, and any up
		# to last may have been.
		set -- $(head -n "$n" "$dir/full" | awk '
			NR == 1 { new = 1; first = 1; last = 0; next }
			new { start = $1; new = 0 }
			$3 == "." { first = start; last = $1; new = 1 }
			END { print first, last }')
		sed "$1,\$d" "$t" > "$dir/in"
		"$bin" "$dir/in" | sed '/^still waiting:$/,$d' > "$dir/before"
		sed "$(($2 + 1)),\$d" "$t" > "$dir/in"
		"$bin" "$dir/in" | sed '/^still waiting:$/,$d' > "$dir/most"

		for torn in no yes; do
			head -n "$n" "$dir/full" > "$dir/log"
			[ $torn = yes ] && sed -n "$((n + 1))p" "$dir/full" |
			    head -c 9 >> "$dir/log"
			"$bin" "$t" "$dir/log" "$batch" > "$dir/after" \
			    2> "$dir/err" ||
			    fail "$t: recovery after log line $n"
			cat "$dir/before" "$dir/after" | diff "$want" - ||
			    fail "$t: results after log line $n"
			cmp "$dir/full" "$dir/log" ||
			    fail "$t: log after log line $n"
		done

		# a receiver that skips numbers it has seen gets no repeats
		cat "$dir/most" "$dir/after" | awk '
			/^#/ { if (substr($1, 2) + 0 <= seen) next
				seen = substr($1, 2) + 0 }
			{ print }' | diff "$want" - ||
		    fail "$t: repeated results after log line $n"
		n=$((n + 1))
	done
}

pids=
for t in tests/*.txt; do
	(crash_test "$t" "$dir/$(basename "$t")") &
	pids="$pids $!"
done
for p in $pids; do
	wait "$p" || exit 1
done
echo "ok recovery, batches of $batch"

# a crash can also lose the middle of the last batch but keep its end
t=tests/basic.txt
"$bin" $t "$dir/whole" "$batch" > /dev/null || fail "$t"
total=$(wc -l < "$dir/whole")
if [ "$batch" -ge "$total" ]; then
	sed '5s/./X/g' "$dir/whole" > "$dir/log"
	"$bin" $t "$dir/log" "$batch" 2> "$dir/err" | diff tests/basic.out - ||
	    fail "a hole in the last batch"
	cmp "$dir/whole" "$dir/log" || fail "log with a hole in the last batch"
	echo "ok hole in the last batch"
	exit 0
fi

# these must be refused, and the files left alone
refuse() {
	cp "$2" "$dir/copy"
	"$bin" "$1" "$2" > "$dir/after" 2> "$dir/err" &&
	    fail "accepted $3"
	[ -s "$dir/after" ] && fail "printed results for $3"
	cmp "$2" "$dir/copy" || fail "changed $3"
}
refuse tests/auction.txt "$dir/whole" "a log of other input"
sed 's/SELL 150 10.00/SELL 151 10.00/' "$dir/whole" > "$dir/bad"
refuse $t "$dir/bad" "a damaged log"
sed '5s/./X/g' "$dir/whole" > "$dir/bad"
refuse $t "$dir/bad" "a log with a record wiped out"
sed 3d "$dir/whole" > "$dir/bad"
refuse $t "$dir/bad" "a log with a command missing"
echo OPEN > "$dir/bad"
refuse $t "$dir/bad" "a file that is not a log"
echo "ok refused bad logs, batches of $batch"
