#!/bin/sh
# Builds build/exchange.jar and build/tests.jar.
set -e
cd "$(dirname "$0")"
mkdir -p build
kotlinc -Werror src/*.kt -include-runtime -d build/exchange.jar &
main=$!
kotlinc -Werror src/*.kt tests/*.kt -include-runtime -d build/tests.jar &
wait $! && wait $main
