#!/bin/sh
set -eu
repo='/mnt/c/Users/anil/Documents/Development/Desktop/tuicon'
exec > "$repo/build/windows-native/linux-check.log" 2>&1
check=$(mktemp -d /tmp/tuicon-native-check.XXXXXX)
printf 'Linux verification directory: %s\n' "$check"
tar -C "$repo" -cf - Makefile src include tests plugins tools | tar -C "$check" -xf -
cd "$check"
make clean
make debug
make test
make sanitize
make lint
make format-check
printf 'Linux verification succeeded\n'
