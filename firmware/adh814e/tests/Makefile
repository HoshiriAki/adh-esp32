# ---------------------------------------------------------------------------
# Host-side unit tests (gcc).  These never touch an SFR.
# ---------------------------------------------------------------------------
CC      ?= gcc
CFLAGS  ?= -O1 -g -Wall -Wextra -Wno-unused-parameter -std=c99
CPPFLAGS := -DBOARD_HOST_TEST=1 -I.. -I.
LDFLAGS  :=

SRCS := test_main.c test_stubs.c \
        ../modbus_crc.c ../matrix_map.c ../modbus_slave.c \
        ../profile.c ../address_resolver.c ../driver_map.c ../output_engine.c \
        ../raw24.c

BIN := run_tests

.PHONY: all run clean
all: $(BIN)

$(BIN): $(SRCS) ../board_config.h ../modbus_slave.h ../matrix_map.h \
        ../modbus_crc.h ../timer_safety.h ../profile.h ../address_resolver.h \
        ../driver_map.h ../output_engine.h ../raw24.h test_stubs.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

run: $(BIN)
	./$(BIN)

clean:
	rm -f $(BIN) *.o
