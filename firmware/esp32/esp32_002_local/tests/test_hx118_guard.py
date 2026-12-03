#!/usr/bin/env python3
"""Compile verbatim HX118 exchange functions; mocked USB/RTOS, no device I/O."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PRE = r'''
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "hx118_host.h"
#include "hx118_receive.h"
enum { RTU_CAPACITY = 256, USB_TX_TIMEOUT_MS = 250, ESP_LOG_WARN = 0, ESP_LOG_INFO = 1 };
#define pdTRUE 1
#define ESP_LOGW(tag_, ...) do { (void)(tag_); if(0) printf(__VA_ARGS__); } while(0)
#define ESP_LOGI(tag_, ...) ESP_LOGW(tag_, __VA_ARGS__)
#define ESP_LOG_BUFFER_HEX_LEVEL(...) ((void)0)
#define LED_ERROR 1
#define LED_MODBUS_TX 2
static void led_status_post(int event) { (void)event; }
static const char *esp_err_to_name(int err) { (void)err; return "mock"; }
static const char *TAG = "test";
static int lock_value, *session_lock = &lock_value, rx_stream, device;
static atomic_bool rx_error, disconnected;
static uint32_t generation;
static bool allowed, expire_on_lock, expire_on_tx, stale, lose_ack, change_usb_on_tx;
static unsigned writes, guards;
static int xSemaphoreTake(int *s, int timeout) { (void)s; (void)timeout; if(expire_on_lock) allowed=false; return 1; }
static void xSemaphoreGive(int *s) { (void)s; }
static bool xStreamBufferIsEmpty(int s) { (void)s; return !stale; }
static size_t xStreamBufferReceive(int s, void *out, size_t n, int ticks) { (void)s; (void)n; (void)ticks; ((char *)out)[0]=0; stale=false; return 1; }
uint32_t hx118_host_generation(void) { return generation; }
static int64_t esp_timer_get_time(void) { return 1000000; }
static bool guard(const void *ctx) { (void)ctx; ++guards; return allowed; }
static esp_err_t cdc_acm_host_data_tx_blocking(int d, const uint8_t *tx, size_t n, uint32_t timeout) {
    (void)d; (void)tx; (void)n; (void)timeout; ++writes;
    if(expire_on_tx) allowed=false;
    if(change_usb_on_tx) generation=0;
    return ESP_OK;
}
static esp_err_t receive_frame(const uint8_t *tx, uint8_t *frame, size_t *used, size_t normal, int64_t deadline) {
    (void)tx; (void)deadline;
    if(lose_ack) { *used=0; return ESP_ERR_TIMEOUT; }
    memset(frame,0,normal); *used=normal; return ESP_OK;
}
'''
POST = r'''
static void reset(void) { allowed=true; expire_on_lock=expire_on_tx=stale=lose_ack=change_usb_on_tx=false; generation=1; writes=guards=0; }
int main(void) {
    uint8_t tx[2]={1,16}, rx[8]; size_t len; bool sent;
    reset(); assert(hx118_exchange_at_generation_guarded(tx,2,rx,8,&len,500,&sent,1,guard,NULL)==ESP_OK);
    assert(writes==1 && guards==1 && sent && len==8);
    reset(); expire_on_lock=true;
    assert(hx118_exchange_at_generation_guarded(tx,2,rx,8,&len,500,&sent,1,guard,NULL)==ESP_ERR_INVALID_STATE);
    assert(writes==0 && guards==1 && !sent && len==0);
    reset(); expire_on_tx=true;
    assert(hx118_exchange_at_generation_guarded(tx,2,rx,8,&len,500,&sent,1,guard,NULL)==ESP_OK);
    assert(writes==1 && guards==1 && sent && len==8); /* later network expiry does not erase RX */
    reset(); expire_on_tx=true; lose_ack=true;
    assert(hx118_exchange_at_generation_guarded(tx,2,rx,8,&len,500,&sent,1,guard,NULL)==ESP_ERR_TIMEOUT);
    assert(writes==1 && guards==1 && sent && len==0);
    reset(); change_usb_on_tx=true;
    assert(hx118_exchange_at_generation_guarded(tx,2,rx,8,&len,500,&sent,1,guard,NULL)==ESP_ERR_INVALID_STATE);
    assert(writes==1 && guards==1 && sent);
    reset(); stale=true;
    assert(hx118_exchange_at_generation_guarded(tx,2,rx,8,&len,500,&sent,1,guard,NULL)==ESP_ERR_INVALID_STATE);
    assert(writes==0 && guards==0 && !sent);
    reset(); generation=2;
    assert(hx118_exchange_at_generation_guarded(tx,2,rx,8,&len,500,&sent,1,guard,NULL)==ESP_ERR_INVALID_STATE);
    assert(writes==0 && guards==0 && !sent);
    reset(); assert(hx118_exchange_at_generation(tx,2,rx,8,&len,500,&sent,1)==ESP_OK && writes==1);
    reset(); assert(hx118_exchange(tx,2,rx,8,&len,500,&sent)==ESP_OK && writes==1);
    puts("PASS actual HX118 exchange: lock-time expiry prevents TX; later network expiry preserves RX; lost ACK ambiguous; USB continuity/stale gates; old wrappers link");
    return 0;
}
'''

def main():
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
    if not cc and Path("C:/msys64/ucrt64/bin/gcc.exe").is_file():
        cc = "C:/msys64/ucrt64/bin/gcc.exe"
    if not cc:
        raise SystemExit("host C compiler required; set CC")
    env = dict(os.environ)
    env["PATH"] = str(Path(cc).resolve().parent) + os.pathsep + env.get("PATH", "")
    src = (ROOT / "main/hx118_host.c").read_text(encoding="utf-8")
    logic = src[src.index("esp_err_t hx118_exchange_at_generation_guarded("):]
    with tempfile.TemporaryDirectory(prefix="hx118-guard-test-") as tmp:
        out = Path(tmp)
        (out / "esp_err.h").write_text("""#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_INVALID_STATE 2
#define ESP_ERR_INVALID_SIZE 3
#define ESP_ERR_TIMEOUT 4
""", encoding="ascii")
        (out / "test.c").write_text(PRE + logic + POST, encoding="utf-8")
        exe = out / ("test.exe" if os.name == "nt" else "test")
        subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic",
                        "-I", str(out), "-I", str(ROOT / "main"),
                        str(out / "test.c"), "-o", str(exe)], check=True, env=env)
        subprocess.run([str(exe)], check=True, env=env)

if __name__ == "__main__":
    main()
