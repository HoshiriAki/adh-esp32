#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
tests/test_adh.sh
tests/test_hx118_receive.sh
test_dir="$(mktemp -d)"
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic -I main \
    main/local_http_policy.c tests/test_local_http.c -o "$test_dir/test_local_http"
"$test_dir/test_local_http"
