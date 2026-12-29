#!/bin/sh
# Kill the exchange with kill -9 at random moments, recover each time, and
# check that a receiver ends up with the results of a run with no crashes. Also
# check after each kill that no result was sent before its command was saved.
# When a run finishes before its kill, start over, until there were enough kills.
# usage: tests/crash.sh path/to/stockExchange path/to/gen lines seed kills

bin=$1
dir=$(mktemp -d) || exit 1
trap 'rm -rf "$dir"' EXIT

fail() {
	echo "FAILED $1"
	exit 1
}

"$2" "$3" "$4" > "$dir/in" || exit 1
"$bin" "$dir/in" > "$dir/want" || fail "run with no crashes"

# run batch [seconds until the kill]; sets status
run() {
	"$bin" "$dir/in" "$dir/log" "$1" > "$dir/out" 2>> "$dir/err" &
	pid=$!
	if [ -n "$2" ]; then
		sleep "$2"
		kill -9 $pid 2> /dev/null
	fi
	wait $pid 2> /dev/null
	status=$?
	# a receiver ignores a line that was cut off
	if [ -n "$(tail -c 1 "$dir/out")" ]; then
		sed '$d' "$dir/out" >> "$dir/received"
	else
		cat "$dir/out" >> "$dir/received"
	fi
}

# check that the log covers every result that was sent
check_saved() {
	touch "$dir/log"		# the kill may have come before it existed
	last=$(awk '$3 == "." { n = $1 } END { print n + 0 }' "$dir/log")
	sed "$((last + 1)),\$d" "$dir/in" > "$dir/saved"
	have=$("$bin" "$dir/saved" | grep -c '^#')
	sent=$(grep '^#' "$dir/received" | tail -n 1 | sed 's/^#//; s/ .*//')
	[ "${sent:-0}" -le "$have" ] ||
	    fail "#$sent was sent, but the log only covers $have results"
}

# check a whole run: repeats must match the first time, and no number may be
# missing
check_results() {
	awk '
		NR == FNR { if (/^#/) want[$1] = $0; next }
		/^#/ {
			n = substr($1, 2) + 0
			if ($0 != want[$1]) { print "wrong: " $0; exit 1 }
			if (n > seen + 1) { print "missing: #" seen + 1; exit 1 }
			if (n <= seen) next
			seen = n
		}
		{ print }' "$dir/want" "$dir/received" > "$dir/got" ||
	    { tail -n 1 "$dir/got"; fail "results after $kills kills"; }
	cmp "$dir/want" "$dir/got" || fail "results after $kills kills"
	repeats=$((repeats + $(wc -l < "$dir/received") - $(wc -l < "$dir/want")))
	finished=$((finished + 1))
}

# more runs than kills, as some finish first
awk -v kills="$5" -v seed="$4" 'BEGIN {
	srand(seed)
	n = split("1 10 100 1000 10000 50000", batch, " ")
	for (i = 0; i < kills * 5; i++)
		printf "%d %.3f\n", batch[int(rand() * n) + 1],
		    0.005 + rand() * 0.06
}' > "$dir/plan"

kills=0
repeats=0
finished=0
status=0
while [ $kills -lt "$5" ] && read -r batch delay; do
	[ $status -eq 137 ] || rm -f "$dir/log" "$dir/received"
	run "$batch" "$delay"
	case $status in
	137) kills=$((kills + 1)); check_saved ;;
	0) check_results ;;	# it finished before the kill
	*) tail -n 1 "$dir/err"; fail "recovery after $kills kills" ;;
	esac
done < "$dir/plan"
[ $kills -ge "$5" ] || fail "only $kills of $5 kills came in time; use more lines"
if [ $status -eq 137 ]; then
	run 1000
	[ $status -eq 0 ] || { tail -n 1 "$dir/err"; fail "last recovery"; }
	check_results
fi
echo "ok $kills kills, $(grep -c dropped "$dir/err") during a save," \
    "$finished runs to the end, $repeats repeats skipped"
