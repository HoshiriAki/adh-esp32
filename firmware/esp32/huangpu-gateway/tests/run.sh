#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -std=c11 -Wall -Wextra -Werror -Imain main/modbus.c tests/test_modbus.c -o "$tmp/test_modbus"
"$tmp/test_modbus"
