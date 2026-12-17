#!/usr/bin/env python3
"""Exercise the field ESP-IDF TLS setup/handshake/export and R22 policy with a private local TLS 1.2 server."""
import os
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import tempfile
import threading

project=Path(__file__).resolve().parents[1]
sdk=Path(os.environ['IDF_PATH'])
mbed=sdk/'components/mbedtls/mbedtls'
archives=Path(os.environ['ML307_MBED_BUILD'])/'library'
def run(args,**kwargs):
    return subprocess.run(list(map(str,args)),check=True,**kwargs)

def function(src, signature):
    start=src.index(signature)
    end=src.index('\n}',start)+2
    return src[start:end]+'\n'

with tempfile.TemporaryDirectory(prefix='tls-resume-') as tmp:
    root=Path(tmp)
    run([sys.executable,project/'tools/tls-resume/prepare.py',sdk,root/'sdk'])
    original = '--reproduce-upstream' in sys.argv
    source=((sdk/'components' if original else root/'sdk')/'esp-tls/esp_tls_mbedtls.c').read_text()
    functions=('esp_err_t esp_create_mbedtls_handle(', 'esp_tls_client_session_t *esp_mbedtls_get_client_session(',
               'void esp_mbedtls_free_client_session(', 'int esp_mbedtls_handshake(')
    (root/'idf_tls_functions.inc').write_text(''.join(function(source,f) for f in functions))
    (root/'esp_transport.h').write_text('#pragma once\ntypedef void *esp_transport_handle_t;\n')
    (root/'esp_timer.h').write_text('#include <stdint.h>\nint64_t esp_timer_get_time(void);\n')
    (root/'esp_log.h').write_text('#include <stdio.h>\n#define ESP_LOGI(tag,msg) fprintf(stderr,"%s\\n",msg)\n')
    (root/'esp_tls.h').write_text('''#pragma once
#include "mbedtls/ssl.h"
typedef struct esp_tls esp_tls_t;
typedef struct { mbedtls_ssl_session saved_session; } esp_tls_client_session_t;
esp_tls_client_session_t *esp_tls_get_client_session(esp_tls_t *);
void *esp_tls_get_ssl_context(esp_tls_t *);
void esp_tls_free_client_session(esp_tls_client_session_t *);
''')
    flags=['cc','-std=c11','-D_DEFAULT_SOURCE','-D_DARWIN_C_SOURCE','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer',
           '-I'+str(root),'-I'+str(mbed/'include'),'-I'+str(project/'main')]
    run(flags+['-Dtime=test_wall','-c',project/'main/erp_tls_resume.c','-o',root/'policy.o'])
    run(flags+[project/'tests/tls_resume/host.c',root/'policy.o',archives/'libmbedtls.a',archives/'libmbedx509.a',
               archives/'libmbedcrypto.a','-o',root/'test'])
    def openssl(*args):
        run(['openssl',*args],cwd=root,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    openssl('req','-x509','-newkey','rsa:2048','-nodes','-keyout','ca.key','-out','ca.pem','-days','3','-subj','/CN=R22 local test CA')
    for name in ('localhost','wrong.example'):
        openssl('req','-new','-newkey','rsa:2048','-nodes','-keyout',name+'.key','-out',name+'.csr','-subj','/CN='+name)
        (root/'ext').write_text('subjectAltName=DNS:'+name+'\nextendedKeyUsage=serverAuth\n')
        openssl('x509','-req','-in',name+'.csr','-CA','ca.pem','-CAkey','ca.key','-CAcreateserial','-days','2','-extfile','ext','-out',name+'.pem')
    def context(name):
        ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.minimum_version=ctx.maximum_version=ssl.TLSVersion.TLSv1_2
        ctx.options |= ssl.OP_NO_TICKET
        ctx.load_cert_chain(str(root/(name+'.pem')),str(root/(name+'.key')))
        return ctx
    one=context('localhost');two=context('localhost');wrong=context('wrong.example')
    listener=socket.socket()
    listener.bind(('127.0.0.1',0));listener.listen()
    port=listener.getsockname()[1];results=[];errors=[]
    def serve():
        try:
            for ctx in ([one,one] if original else [one,one,two,wrong]+[two]*9):
                raw,_=listener.accept()
                with raw:
                    raw.settimeout(7)
                    try:
                        with ctx.wrap_socket(raw,server_side=True) as conn:
                            req=b''
                            while b'\r\n\r\n' not in req:
                                part=conn.recv(4096)
                                if not part: break
                                req+=part
                            assert req.startswith(b'GET /fixture ')
                            results.append('reused' if conn.session_reused else 'new')
                            conn.sendall(b'HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nOK')
                            try: conn.unwrap().close()
                            except OSError: pass
                    except ssl.SSLError:
                        if original and results == ['new']:
                            results.append('upstream-resume-failed-before-http')
                        elif ctx is wrong:
                            results.append('certificate-rejected-before-http')
                        else: raise
        except Exception as exc:
            errors.append(repr(exc))
    thread=threading.Thread(target=serve,daemon=True);thread.start()
    env=dict(os.environ)
    if original: env['R22_REPRODUCE_IDF']='1'
    run([root/'test',port,root/'ca.pem'],timeout=40,env=env,cwd=root)
    thread.join(5);listener.close()
    expected=['new','upstream-resume-failed-before-http'] if original else ['new','reused','new','certificate-rejected-before-http']+['new']*3+['reused']+['new']*5
    assert not errors and results==expected,(errors,results)
    print('PASS independent server outcomes:',','.join(results))
