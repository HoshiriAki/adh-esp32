#!/bin/sh
set -eu

test_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
build_dir=$(mktemp -d "$test_dir/.hx118-test.XXXXXX")
trap 'rm -rf "$build_dir"' EXIT HUP INT TERM

cc -std=c11 -Wall -Wextra -Werror -pedantic -I "$test_dir/../main" \
    "$test_dir/test_hx118_receive.c" -o "$build_dir/test_hx118_receive"
"$build_dir/test_hx118_receive"
