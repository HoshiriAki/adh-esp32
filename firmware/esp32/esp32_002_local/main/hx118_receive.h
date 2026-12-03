#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    HX118_EXCEPTION_LENGTH = 5,
    HX118_QUIET_US = 30000,
};

typedef enum {
    HX118_RX_WAITING,
    HX118_RX_COMPLETE,
    HX118_RX_TIMED_OUT,
    HX118_RX_LINK_LOST,
} hx118_rx_status_t;

typedef struct {
    uint8_t function;
    size_t normal_length;
    int64_t deadline_us;
    size_t length;
    int64_t quiet_until_us;
} hx118_rx_frame_t;

/* bytes is the assembled buffer, including the most recent fragment. */
static inline bool hx118_rx_append(hx118_rx_frame_t *frame, const uint8_t *bytes,
                                   size_t received, int64_t now_us)
{
    frame->length += received;
    size_t expected = frame->normal_length;
    if (frame->length >= 2 && bytes[1] == (uint8_t)(frame->function | 0x80)) {
        expected = HX118_EXCEPTION_LENGTH;
    }
    if (frame->length > expected) {
        return false;
    }
    if (frame->length == expected) {
        frame->quiet_until_us = now_us + HX118_QUIET_US;
    }
    return true;
}

static inline hx118_rx_status_t hx118_rx_status(const hx118_rx_frame_t *frame,
                                                int64_t now_us, bool pending_data,
                                                bool link_available)
{
    if (!link_available) {
        return HX118_RX_LINK_LOST;
    }
    if (frame->quiet_until_us && now_us >= frame->quiet_until_us && !pending_data) {
        return HX118_RX_COMPLETE;
    }
    if (now_us >= frame->deadline_us) {
        return HX118_RX_TIMED_OUT;
    }
    return HX118_RX_WAITING;
}
