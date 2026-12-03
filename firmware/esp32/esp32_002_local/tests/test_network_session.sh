#!/bin/sh
set -eu
cd "$(dirname "$0")"
if [ -z "${CJSON_DIR:-}" ]; then
  if [ -z "${IDF_PATH:-}" ]; then
    echo 'Set CJSON_DIR to a cJSON source checkout, or source ESP-IDF to set IDF_PATH.' >&2
    exit 2
  fi
  CJSON_DIR="$IDF_PATH/components/json/cJSON"
fi
if [ ! -f "$CJSON_DIR/cJSON.c" ] || [ ! -f "$CJSON_DIR/cJSON.h" ]; then
  echo 'CJSON_DIR must contain cJSON.c and cJSON.h.' >&2
  exit 2
fi
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
${CC:-cc} ${CFLAGS:-} -std=c11 -Wall -Wextra -Werror -DML307_HOST_TEST -I network_stubs -I ../main -I "$CJSON_DIR" \
  test_network_session.c ../main/network_manager.c ../main/server_session.c ../main/erp_gateway.c ../main/ml307_at.c ../main/ml307_socket.c ../main/telemetry.c \
  "$CJSON_DIR/cJSON.c" -lm -o "$out/network-session"
"$out/network-session"
python3 test_network_worker_gate.py
