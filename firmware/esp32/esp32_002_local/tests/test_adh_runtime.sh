#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
test_dir="$(mktemp -d)"
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic -pthread \
    ${ADH_RUNTIME_CFLAGS:-} -I tests/adh_runtime_stubs -I main \
    main/adh_local.c main/modbus_rtu.c tests/test_adh_runtime.c \
    -o "$test_dir/test_adh_runtime"
"$test_dir/test_adh_runtime"
# Extra actual-source white-box build seeds the boot-local counter near MAX;
# production code needs no test hook and normal build remains separate TUs.
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic -pthread \
    ${ADH_RUNTIME_CFLAGS:-} -DADH_RUNTIME_WHITEBOX \
    -I tests/adh_runtime_stubs -I main \
    main/modbus_rtu.c tests/test_adh_runtime.c \
    -o "$test_dir/test_adh_runtime_saturation"
"$test_dir/test_adh_runtime_saturation"
