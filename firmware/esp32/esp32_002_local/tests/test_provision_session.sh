#!/bin/sh
set -eu
# Superset, not replacement: test_provision_session.c includes unchanged original
# test_network_session.c and executes its FULL original main before new checks.
# No call to test_network_session.sh here: its delegating entry cannot recurse.
cd "$(dirname "$0")"
CJSON_DIR="${CJSON_DIR:-${IDF_PATH:?Set IDF_PATH or CJSON_DIR}/components/json/cJSON}"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
${CC:-cc} ${CFLAGS:-} -std=c11 -Wall -Wextra -Werror -DML307_HOST_TEST -I network_stubs -I ../main -I "$CJSON_DIR" \
 test_provision_session.c ../main/network_manager.c ../main/server_session.c ../main/erp_gateway.c ../main/ml307_at.c ../main/ml307_socket.c ../main/telemetry.c \
 "$CJSON_DIR/cJSON.c" -lm -Wl,--wrap=time -o "$out/provision-session"
"$out/provision-session"
# Each exec starts a genuinely new process/BSS, not an init pretending to reboot.
first_boot=$("$out/provision-session" --process-boot-fixture)
second_boot=$("$out/provision-session" --process-boot-fixture)
test -n "$first_boot" && test "$first_boot" != "$second_boot"
echo 'provision process-boot fixture: PASS (lazy pre-init bootId stable per boot, distinct between real processes)'
python3 test_provision_session_transport.py
python3 test_network_worker_gate.py
