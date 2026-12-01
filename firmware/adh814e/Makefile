# ---------------------------------------------------------------------------
# ADH814E-V1.0  --  10x10 electromagnetic-lock cabinet controller
#                   STC8G2K48S4 @ 24 MHz internal IRC
#
# Toolchain: SDCC 4.x (mcs51)
#
# Usage:
#   make            build build/adh814e.hex
#   make clean      remove build/
#   make test       build and run the host unit tests (needs gcc)
#   make map        show the memory usage summary
#
# The .hex produced by `make` is directly loadable with STC-ISP.
# ---------------------------------------------------------------------------

TARGET      := adh814e
BUILD_DIR   := build

# ---- toolchain -----------------------------------------------------------
# On Linux/macOS SDCC is normally on PATH.  On Windows set SDCC_BIN, e.g.
#   make SDCC_BIN="C:/SDCC/bin"
ifdef SDCC_BIN
  SDCC      := $(SDCC_BIN)/sdcc
  PACKIHX   := $(SDCC_BIN)/packihx
else
  SDCC      := sdcc
  PACKIHX   := packihx
endif

# ---- sources -------------------------------------------------------------
SRCS := main.c \
        hc595_matrix.c \
        timer_safety.c \
        matrix_map.c \
        profile.c \
        address_resolver.c \
        driver_map.c \
        output_engine.c \
        raw24.c \
        modbus_crc.c \
        modbus_slave.c \
        rs485_link.c \
        board_io.c

RELS := $(addprefix $(BUILD_DIR)/,$(SRCS:.c=.rel))

# ---- flags ---------------------------------------------------------------
# --model-small   : variables default to the 8051 internal RAM (fast).
# --iram-size     : STC8G has 256 bytes of internal RAM.
# --code-size     : 48 KB flash on the STC8G2K48S4.
#
# --stack-auto  (v1.1.0, MEASURED DECISION -- see docs/TEST_REPORT.md)
#   The STC8G2K48S4 has only 128 bytes of directly addressable RAM (DSEG) and
#   the shipped v1.0.1 baseline already consumed ALL of it:
#       v1.0.1  : DSEG 124/128, OSEG 6/6, stack 140 bytes
#   The multi-profile extension adds five modules whose parameter blocks alone
#   need ~40 more DSEG bytes, which cannot fit in 4 free bytes.
#
#   --stack-auto moves function parameters and locals from the static DSEG
#   overlay onto the stack, which lives in the SAME internal RAM but is
#   allocated dynamically and shared between calls.  Measured result:
#       v1.1.0  : DSEG 113/128, OSEG 0, stack 223 bytes, xdata 334/2048
#   i.e. the stack grew from 140 to 223 bytes while every persistent object
#   stayed where it was.  This is a build-option change, not a source change:
#   the Timer0 pulse-cut path is untouched and its timing is bounded by the
#   same fixed instruction sequence (the ISR simply gets a normal prologue).
#
#   The earlier note in this file said "--stack-auto is intentionally NOT
#   used".  That was true while the firmware fitted in 128 bytes of DSEG; it
#   is no longer true, and the trade-off is now recorded with numbers rather
#   than being silently reversed.
CFLAGS := -mmcs51 --model-small --stack-auto \
          --iram-size 256 \
          --xram-size 2048 \
          --code-size 49152 \
          --std-c99 \
          --opt-code-speed \
          -I$(CURDIR)

LDFLAGS := -mmcs51 --model-small --stack-auto \
           --iram-size 256 \
           --xram-size 2048 \
           --code-size 49152 \
           --out-fmt-ihx

# ---------------------------------------------------------------------------
.PHONY: all clean test map size help

all: $(BUILD_DIR)/$(TARGET).hex

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.rel: %.c board_config.h stc8g_regs.h | $(BUILD_DIR)
	$(SDCC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/$(TARGET).ihx: $(RELS)
	$(SDCC) $(LDFLAGS) -o $@ $(RELS)

$(BUILD_DIR)/$(TARGET).hex: $(BUILD_DIR)/$(TARGET).ihx
	$(PACKIHX) $< > $@
	@echo "---------------------------------------------"
	@echo "HEX ready: $@"
	@echo "---------------------------------------------"

size: $(BUILD_DIR)/$(TARGET).ihx
	@$(SDCC) --help > /dev/null 2>&1 || true
	@echo "Flash usage (bytes):"
	@awk '/^ *ROM\/EPROM/{print "  ROM : " $$NF " of 49152"}' \
	     $(BUILD_DIR)/$(TARGET).mem 2>/dev/null || true

map: $(BUILD_DIR)/$(TARGET).ihx
	@cat $(BUILD_DIR)/$(TARGET).mem 2>/dev/null || true

clean:
	@rm -rf $(BUILD_DIR)
	@echo "cleaned"

test:
	$(MAKE) -C tests run

help:
	@echo "targets: all (default), clean, size, map, test"
