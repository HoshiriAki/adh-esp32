#!/usr/bin/env python3
"""Real erp_https.c, native interface/DNS/TLS/OTA fault tests. No hardware/network.
Outputs are outside the repository; original HTTPS lifetime regression is separate.
"""
import ast, os, pathlib, subprocess, sys, tempfile
ROOT = pathlib.Path(__file__).resolve().parent
# Reuse the original SDK boundary declarations WITHOUT executing its test runner.
tree = ast.parse((ROOT / 'test_provision_session_transport.py').read_text())
headers = next(ast.literal_eval(n.value) for n in tree.body if isinstance(n, ast.Assign) and any(isinstance(t, ast.Name) and t.id == 'headers' for t in n.targets))
headers['esp_tls_errors.h'] = '#define ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST 0x8004\n#define ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT 0x8006\n'
headers['esp_http_client.h'] += '\n#define ESP_ERR_HTTP_CONNECT 0x7002\n'
headers['esp_http_client.h'] += '\nesp_err_t esp_http_client_delete_header(esp_http_client_handle_t, const char *);\n'
headers['esp_transport.h'] += '\nint esp_transport_get_socket(esp_transport_handle_t);\n'
headers['esp_transport_ssl.h'] += '\n#include <net/if.h>\nvoid esp_transport_ssl_set_interface_name(esp_transport_handle_t,struct ifreq *);\n'
headers['esp_netif.h'] = '''#pragma once
#include "esp_err.h"
#include <stdint.h>
typedef struct esp_netif_obj { int id; } esp_netif_t;
typedef struct { struct { int type; union { struct { uint32_t addr; } ip4; } u_addr; } ip; } esp_netif_dns_info_t;
#define ESP_IPADDR_TYPE_V4 0
#define ESP_NETIF_DNS_MAIN 0
#define ESP_NETIF_DNS_BACKUP 1
esp_err_t esp_netif_get_dns_info(esp_netif_t *,int,esp_netif_dns_info_t *);
'''
headers['esp_random.h'] = '#pragma once\n#include <stdint.h>\nuint32_t esp_random(void);\n'
headers['lwip/sockets.h'] = '''#pragma once
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <net/if.h>
#include <unistd.h>
#ifndef SO_BINDTODEVICE
#define SO_BINDTODEVICE 25 /* SDK boundary fake on macOS */
#endif
#define socket fake_socket
#define setsockopt fake_setsockopt
#define connect fake_connect
#define send fake_send
#define recv fake_recv
#define close(...) fake_close(__VA_ARGS__)
int fake_socket(int,int,int);
int fake_setsockopt(int,int,int,const void *,socklen_t);
int fake_connect(int,const struct sockaddr *,socklen_t);
ssize_t fake_send(int,const void *,size_t,int);
ssize_t fake_recv(int,void *,size_t,int);
int fake_close(int);
'''
base = pathlib.Path(os.environ.get('HTTPS_TEST_OUTPUT', '/mnt/c/Users/Hoshi/AppData/Local/adh-esp32/issue20-20261204/https'))
base.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix='native-https-', dir=base) as tmp:
    out = pathlib.Path(tmp)
    for name, text in headers.items():
        p = out / name; p.parent.mkdir(parents=True, exist_ok=True); p.write_text(text)
    cmd = [os.environ.get('CC', 'cc'), '-D_DEFAULT_SOURCE', '-DCONFIG_CAB_ETHERNET_W5500=1', '-DCONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT=1', '-std=c11', '-Wall', '-Wextra', '-Werror', '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie', '-ffunction-sections', '-fdata-sections', f'-I{out}', f'-I{ROOT / "network_stubs"}', f'-I{ROOT.parent / "main"}', str(ROOT / 'test_ethernet_https.c'), '-pthread', '-Wl,--gc-sections', '-o', str(out / 'test')]
    if sys.platform == 'darwin':
        cmd = [flag for flag in cmd if flag not in ('-fno-pie', '-no-pie', '-Wl,--gc-sections')]
        cmd += ['-D_DARWIN_C_SOURCE', '-Wl,-dead_strip', '-Wno-deprecated-declarations']
    print(' '.join(cmd), flush=True)
    for wired, resume in ((0, 0), (1, 0), (1, 1)):
        subprocess.run([*cmd, f'-DCONFIG_CAB_ETHERNET_ONLY={wired}', f'-DCONFIG_ESP_TLS_CLIENT_SESSION_TICKETS={resume}'], check=True)
        subprocess.run([str(out / 'test')], check=True, env={**os.environ, 'ASAN_OPTIONS': f'detect_leaks={int(sys.platform != "darwin")}:halt_on_error=1'})
