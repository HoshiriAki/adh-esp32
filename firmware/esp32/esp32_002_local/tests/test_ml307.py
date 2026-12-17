#!/usr/bin/env python3
"""Native production C transcript + real mbedTLS certificates/HTTP fault tests.
Requires gcc, openssl, Python ssl, native mbedTLS 3.x built from the IDF source.
Set IDF_PATH (or ML307_MBED_SOURCE), and ML307_MBED_BUILD to native archives.
No serial device, PPP, network service, or hardware is used (loopback only).
"""
import os, pathlib, subprocess, tempfile, ssl, socket, threading, datetime, sys
ROOT=pathlib.Path(__file__).resolve().parents[1]
source=os.getenv('ML307_MBED_SOURCE')
if not source and os.getenv('IDF_PATH'): source=str(pathlib.Path(os.environ['IDF_PATH'])/'components/mbedtls/mbedtls')
if not source: raise SystemExit('Set IDF_PATH or ML307_MBED_SOURCE; see docs/CELLULAR_TRANSPORT.md')
SRC=pathlib.Path(source)
BUILD=pathlib.Path(os.getenv('ML307_MBED_BUILD',str(pathlib.Path(tempfile.gettempdir())/'ml307-mbedtls-native')))
def run(cmd,**kw): return subprocess.run([str(c) for c in cmd],check=True,**kw)
run([sys.executable, ROOT/'tests/test_ml307_resources.py'])
run([sys.executable, ROOT/'tests/test_ml307_select_gates.py'])
with tempfile.TemporaryDirectory(prefix='ml307-tests-') as directory:
 d=pathlib.Path(directory)
 headers={
 'esp_err.h':'#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\n#define ESP_ERR_INVALID_ARG 1\n#define ESP_ERR_INVALID_STATE 2\n#define ESP_ERR_INVALID_RESPONSE 3\n#define ESP_ERR_INVALID_SIZE 4\n#define ESP_ERR_NO_MEM 5\n#define ESP_ERR_NOT_SUPPORTED 6\n',
 'esp_random.h':'#pragma once\n#include <stddef.h>\nvoid esp_fill_random(void *,size_t);\n',
 'esp_timer.h':'#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n',
 'esp_crt_bundle.h':'#pragma once\n#include "mbedtls/ssl.h"\nint esp_crt_bundle_attach(mbedtls_ssl_config*);\nvoid esp_crt_bundle_detach(mbedtls_ssl_config*);\n',
 }
 for n,v in headers.items(): (d/n).write_text(v)
 common=['gcc','-std=c11','-D_POSIX_C_SOURCE=200809L','-Wall','-Wextra','-Werror','-g','-I'+str(d),'-I'+str(ROOT/'main')]
 run(common+['-DML307_HOST_TEST',ROOT/'tests/test_ml307_socket.c',ROOT/'main/ml307_socket.c',ROOT/'main/ml307_at.c','-o',d/'socket'])
 run([d/'socket'])
 run(common+['-DML307_HOST_TEST',ROOT/'tests/test_ml307_pdp.c',ROOT/'main/ml307_socket.c',ROOT/'main/ml307_at.c','-o',d/'pdp'])
 run([d/'pdp'])
 run(common+['-DML307_HOST_TEST','-fsanitize=address,undefined','-fno-omit-frame-pointer',ROOT/'tests/test_ml307_pdp.c',ROOT/'main/ml307_socket.c',ROOT/'main/ml307_at.c','-o',d/'pdp-sanitized'])
 run([d/'pdp-sanitized'])
 if not (BUILD/'library/libmbedtls.a').exists(): raise SystemExit('Build native mbedTLS first; see CELLULAR_TRANSPORT.md')
 run(common+['-I'+str(SRC/'include'),ROOT/'tests/test_ml307_tls_host.c',ROOT/'main/ml307_socket.c',ROOT/'main/ml307_tls.c',BUILD/'library/libmbedtls.a',BUILD/'library/libmbedx509.a',BUILD/'library/libmbedcrypto.a','-lcrypto','-o',d/'tls'])
 def openssl(*args):run(['openssl',*args],cwd=d,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
 openssl('req','-x509','-newkey','rsa:2048','-nodes','-keyout','ca.key','-out','ca.pem','-subj','/CN=ML307 test root','-days','3')
 openssl('req','-new','-newkey','rsa:2048','-nodes','-keyout','server.key','-out','server.csr','-subj','/CN=localhost')
 (d/'ext').write_text('subjectAltName=DNS:localhost\nextendedKeyUsage=serverAuth\n')
 openssl('x509','-req','-in','server.csr','-CA','ca.pem','-CAkey','ca.key','-CAcreateserial','-out','good.pem','-days','2','-extfile','ext')
 (d/'extbad').write_text('subjectAltName=DNS:wrong.example\nextendedKeyUsage=serverAuth\n')
 openssl('x509','-req','-in','server.csr','-CA','ca.pem','-CAkey','ca.key','-CAcreateserial','-out','wrong.pem','-days','2','-extfile','extbad')
 openssl('req','-x509','-key','server.key','-out','untrusted.pem','-subj','/CN=localhost','-days','2','-addext','subjectAltName=DNS:localhost')
 # openssl ca supports exact expired/future validity dates without system clock changes.
 (d/'index').write_text('');(d/'serial').write_text('1000\n')
 (d/'ca.cnf').write_text(f'[ca]\ndefault_ca=local\n[local]\ndatabase={d}/index\nserial={d}/serial\nnew_certs_dir={d}\ncertificate={d}/ca.pem\nprivate_key={d}/ca.key\ndefault_md=sha256\npolicy=policy\n[policy]\ncommonName=supplied\n')
 openssl('ca','-batch','-config','ca.cnf','-in','server.csr','-out','expired.pem','-startdate','200101000000Z','-enddate','210101000000Z','-extfile','ext')
 # Allow the same subject for a second distinct certificate.
 (d/'index').write_text('')
 openssl('ca','-batch','-config','ca.cnf','-in','server.csr','-out','future.pem','-startdate','370101000000Z','-enddate','371201000000Z','-extfile','ext')
 tests=[('trusted','good.pem',b'HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nOK',True),
 ('generation_cancel','good.pem',b'HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nOK',2),
 ('hostname','wrong.pem',b'',False),('untrusted','untrusted.pem',b'',False),('expired','expired.pem',b'',False),('future','future.pem',b'',False),
 ('chunked','good.pem',b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nO\r\n1\r\nK\r\n0\r\nX-End: yes\r\n\r\n',True),
 ('cl_te','good.pem',b'HTTP/1.1 200 OK\r\nContent-Length: 2\r\nTransfer-Encoding: chunked\r\n\r\nOK',False),
 ('duplicate_cl','good.pem',b'HTTP/1.1 200 OK\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\nOK',False),
 ('truncated','good.pem',b'HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nOK',False),
 ('bad_chunk','good.pem',b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nOKxx0\r\n\r\n',False),
 ('oversize','good.pem',b'HTTP/1.1 200 OK\r\nContent-Length: 33554433\r\n\r\n',False)]
 for name,cert,wire,success in tests:
  listener=socket.socket();listener.bind(('127.0.0.1',0));listener.listen(1);port=listener.getsockname()[1];seen=[];errors=[]
  def serve():
   try:
    conn,_=listener.accept();conn.settimeout(12)
    context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);context.load_cert_chain(str(d/cert),str(d/'server.key'))
    try:
     with context.wrap_socket(conn,server_side=True) as stream:
      request=b''
      while b'\r\n\r\n' not in request:
       part=stream.recv(4096)
       if not part: break
       request+=part
      head,_,body=request.partition(b'\r\n\r\n')
      content_length=0
      for header in head.split(b'\r\n')[1:]:
       if header.lower().startswith(b'content-length:'): content_length=int(header.split(b':',1)[1])
      while len(body)<content_length:
       part=stream.recv(4096)
       if not part:break
       body+=part
      seen.append(request)
      # Deliberately fragment TLS records/HTTP framing, including CRLF boundaries.
      for i in range(0,len(wire),7): stream.sendall(wire[i:i+7])
    except (ssl.SSLError,ConnectionError):pass
   except Exception as exc:errors.append(exc)
   finally:listener.close()
  thread=threading.Thread(target=serve);thread.start()
  env=dict(os.environ,ML307_CA=str(d/'ca.pem'))
  run([d/'tls',str(port),str(int(success))],env=env,timeout=25)
  thread.join(15);assert not thread.is_alive() and not errors,(name,errors)
  if cert!='good.pem': assert not any(seen),f'{name}: HTTP leaked before certificate acceptance'
  print('PASS',name,flush=True)
 print('ML307 real certificate chain/hostname/expired/future rejection + bounded HTTP fault tests PASS')
