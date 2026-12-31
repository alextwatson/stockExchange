#!/bin/sh
# Run the same commands through the C++ engine and the Kotlin model, and check
# that they agree on every order, trade, cancel, rejection and auction.
# usage: tests/compare.sh path/to/stockExchange path/to/gen lines seed

bin=$1
gen=$2
lines=$3
seed=$4
dir=$(mktemp -d) || exit 1
trap 'rm -rf "$dir"' EXIT

# The two print the same results in different words, so use the model's. Lines
# not known here are left alone, and so make the check fail.
translate() {
	sed -E '/^still waiting:$/,$d
		s/^#[0-9]+ //
		/^(market open|market closed|auction: nothing matched)$/d
		s/^order ([0-9]+): .*/ACCEPTED \1/
		s/^  trade: ([0-9]+) at ([0-9.]+) \(buy order ([0-9]+), sell order ([0-9]+)\)$/TRADE buy \3 sell \4 \1 @ \2/
		s/^cancelled order ([0-9]+): ([0-9]+) shares$/CANCELLED \1 \2/
		s/^auction: ([0-9]+) shares at ([0-9.]+)$/AUCTION \1 @ \2/
		s/^line ([0-9]+) rejected: .*/REJECTED line \1/'
}

# compare file name
compare() {
	"$bin" "$1" > "$dir/$2.out" || { echo "FAILED $2: C++ engine"; return 1; }
	kotlin-model/exchange "$1" > "$dir/$2.model" ||
	    { echo "FAILED $2: Kotlin model"; return 1; }
	translate < "$dir/$2.out" > "$dir/$2.c"
	# the reasons for rejections are worded differently
	sed -E 's/^(REJECTED line [0-9]+): .*/\1/' "$dir/$2.model" \
	    > "$dir/$2.kt"
	if ! diff "$dir/$2.c" "$dir/$2.kt" > "$dir/$2.diff"; then
		echo "FAILED $2: C++ engine <, Kotlin model >"
		head -n 10 "$dir/$2.diff"
		return 1
	fi
	echo "ok same results for $2:" $(wc -l < "$dir/$2.c")
}

pids=
for n in 0 1 2 3; do
	s=$((seed + n))
	"$gen" "$lines" "$s" > "$dir/$s.txt" || exit 1
	compare "$dir/$s.txt" "seed $s" &
	pids="$pids $!"
done
(
	bad=0
	for t in tests/*.txt; do
		compare "$t" "$(basename "$t")" || bad=1
	done
	exit $bad
) &
pids="$pids $!"

bad=0
for p in $pids; do
	wait "$p" || bad=1
done
exit $bad
