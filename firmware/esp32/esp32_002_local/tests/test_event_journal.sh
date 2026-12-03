#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
test_dir="$(mktemp -d)"
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic \
    ${EVENT_TEST_CFLAGS:-} -DEVENT_JOURNAL_HOST_TEST \
    -I tests/test_event_stubs -I main \
    main/event_journal.c tests/test_event_journal.c \
    -o "$test_dir/test_event_journal"
"$test_dir/test_event_journal"
# Also syntax-check the production auto-writer path (not host-test excluded).
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic \
    -I tests/test_event_stubs -I main -c main/event_journal.c \
    -o "$test_dir/event_journal_production.o"
