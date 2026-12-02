#include <assert.h>
#include <stdio.h>

#include "hx118_receive.h"

static hx118_rx_frame_t new_ack_frame(void)
{
    return (hx118_rx_frame_t){
        .function = 0x10,
        .normal_length = 8,
        .deadline_us = 100000,
    };
}

static void fragmented_ack(void)
{
    const uint8_t ack[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03, 0x51, 0xF6};
    hx118_rx_frame_t frame = new_ack_frame();
    assert(hx118_rx_append(&frame, ack, 1, 2000));
    assert(hx118_rx_status(&frame, 5000, false, true) == HX118_RX_WAITING);
    assert(hx118_rx_append(&frame, ack, 2, 7000));
    assert(hx118_rx_append(&frame, ack, 5, 20000));
    assert(frame.length == sizeof ack);
    assert(hx118_rx_status(&frame, 49999, false, true) == HX118_RX_WAITING);
    assert(hx118_rx_status(&frame, 50000, false, true) == HX118_RX_COMPLETE);
}

static void fragmented_exception(void)
{
    const uint8_t exception[] = {0x01, 0x90, 0x06, 0xCC, 0x02};
    hx118_rx_frame_t frame = new_ack_frame();
    assert(hx118_rx_append(&frame, exception, 2, 2000));
    assert(hx118_rx_status(&frame, 13000, false, true) == HX118_RX_WAITING);
    assert(hx118_rx_append(&frame, exception, 3, 14000));
    assert(frame.length == sizeof exception);
    assert(hx118_rx_status(&frame, 44000, false, true) == HX118_RX_COMPLETE);
}

static void rejects_extra_bytes(void)
{
    const uint8_t overlong[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03, 0x51, 0xF6, 0x5A};
    hx118_rx_frame_t frame = new_ack_frame();
    assert(hx118_rx_append(&frame, overlong, 8, 3000));
    assert(hx118_rx_status(&frame, 33000, true, true) == HX118_RX_WAITING);
    assert(!hx118_rx_append(&frame, overlong, 1, 33000));
    assert(frame.length == sizeof overlong);
}

static void no_response_times_out(void)
{
    hx118_rx_frame_t frame = new_ack_frame();
    assert(hx118_rx_status(&frame, 99999, false, true) == HX118_RX_WAITING);
    assert(hx118_rx_status(&frame, 100000, false, true) == HX118_RX_TIMED_OUT);
    assert(frame.length == 0);
}

static void partial_response_times_out(void)
{
    const uint8_t partial[] = {0x01, 0x10, 0x01};
    hx118_rx_frame_t frame = new_ack_frame();
    assert(hx118_rx_append(&frame, partial, sizeof partial, 3000));
    assert(hx118_rx_status(&frame, 100000, false, true) == HX118_RX_TIMED_OUT);
    assert(frame.length == sizeof partial);
}

static void disconnect_during_response(void)
{
    const uint8_t partial[] = {0x01, 0x10, 0x01};
    hx118_rx_frame_t frame = new_ack_frame();
    assert(hx118_rx_append(&frame, partial, sizeof partial, 3000));
    assert(hx118_rx_status(&frame, 5000, false, false) == HX118_RX_LINK_LOST);
    assert(frame.length == sizeof partial);

    frame = new_ack_frame();
    assert(hx118_rx_status(&frame, 1000, false, true) == HX118_RX_WAITING);
    assert(frame.length == 0);
}

int main(void)
{
    fragmented_ack();
    fragmented_exception();
    rejects_extra_bytes();
    no_response_times_out();
    partial_response_times_out();
    disconnect_during_response();
    puts("HX118 receive logic: 6 tests passed");
}
