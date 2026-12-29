#!/bin/sh
# Send commands one at a time, each only after the reply to the one before.
# This would hang if a command had to wait for others to fill its batch.
# usage: tests/live.sh path/to/stockExchange

dir=$(mktemp -d) || exit 1
trap 'rm -rf "$dir"' EXIT
mkfifo "$dir/in" "$dir/out"

"$1" "$dir/in" "$dir/log" > "$dir/out" &
pid=$!
(sleep 10; kill $pid) 2> /dev/null > /dev/null &
timer=$!
exec 4< "$dir/out" 3> "$dir/in"

bad=0
ask() {
	echo "$1" >&3
	read -r reply <&4
	[ "$reply" = "$2" ] || { echo "FAILED $1: got '$reply'"; bad=1; }
}
ask "SELL 5 10.00" "#1 order 1: sell 5 at 10.00"
ask "CANCEL 1" "#2 cancelled order 1: 5 shares"
printf 'BUY 7 ' >&3	# half a command must not run, or hold up others
ask "9.00" "#3 order 2: buy 7 at 9.00"
exec 3>&-
cat <&4 > /dev/null
kill $timer 2> /dev/null
wait $timer 2> /dev/null
[ $bad -eq 0 ] && echo "ok live commands"
exit $bad
