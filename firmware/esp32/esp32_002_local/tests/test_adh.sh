#!/bin/sh
set -eu

test_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
build_dir=$(mktemp -d "$test_dir/.adh-test.XXXXXX")
trap 'rm -rf "$build_dir"' EXIT HUP INT TERM

cc -std=c11 -Wall -Wextra -Werror -pedantic -I "$test_dir/../main" \
    "$test_dir/test_adh_e100.c" "$test_dir/../main/modbus_rtu.c" -o "$build_dir/test_adh_e100"
"$build_dir/test_adh_e100"
