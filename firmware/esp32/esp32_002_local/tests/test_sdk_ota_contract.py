#!/usr/bin/env python3
"""Node SDK -> actual firmware C JSON/canonical/RSA verification (no device).

Build sdk/server first. Requires Node22+, gcc, IDF cJSON via CJSON_DIR/IDF_PATH.
MBEDTLS_SOURCE may select a local 2.28 source tree; otherwise downloads the
SHA-256-pinned official 2.28.9 archive just like the existing OTA host tests.
NODE_BINARY can also select Windows Node from WSL; no private key is written.
"""
import ast
import hashlib
import io
import json
import os
from pathlib import Path, PureWindowsPath
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request

PROJECT = Path(__file__).resolve().parents[1]
REPO = PROJECT.parents[2]
SDK = REPO / 'sdk/server'


def main():
    node = os.environ.get('NODE_BINARY') or shutil.which('node')
    cc = os.environ.get('CC') or shutil.which('gcc')
    if not node or not cc:
        raise SystemExit('Set NODE_BINARY to Node22+ and CC to a C11 compiler')
    module = SDK / 'dist/src/ota.js'
    if not module.is_file():
        raise SystemExit('Build sdk/server first (dist/src/ota.js is required)')
    cjson = Path(os.environ.get('CJSON_DIR') or (Path(os.environ.get('IDF_PATH', '')) / 'components/json/cJSON'))
    if not (cjson/'cJSON.c').is_file():
        raise SystemExit('Set CJSON_DIR or activate ESP-IDF before the cross-language test')
    windows_node = os.name != 'nt' and str(node).lower().endswith('.exe')
    def node_path(path):
        if windows_node:
            return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip()
        return str(path)
    module_uri = PureWindowsPath(node_path(module)).as_uri() if windows_node else module.as_uri()
    # Reuse the declared ESP boundary stubs as data, without importing/running
    # the older test module or requiring its Python cryptography dependency.
    tree = ast.parse((PROJECT/'tests/test_ota_isp.py').read_text())
    stubs = next(ast.literal_eval(s.value) for s in tree.body if isinstance(s, ast.Assign)
                 and any(isinstance(t, ast.Name) and t.id == 'STUBS' for t in s.targets))
    with tempfile.TemporaryDirectory(prefix='adh-sdk-c-contract-') as temp:
        build = Path(temp)
        source = os.environ.get('MBEDTLS_SOURCE')
        if source:
            mbed = Path(source)
        else:
            data = urllib.request.urlopen('https://codeload.github.com/Mbed-TLS/mbedtls/tar.gz/refs/tags/v2.28.9', timeout=90).read()
            digest = hashlib.sha256(data).hexdigest()
            assert digest == 'e4dbcf86a4fb31506482888560f02b161e0ecfb82fee0643abcfc86abee5817e'
            print('mbedTLS archive SHA256', digest, flush=True)
            with tarfile.open(fileobj=io.BytesIO(data)) as archive:
                for member in archive.getmembers():
                    p = Path(member.name)
                    if p.is_absolute() or '..' in p.parts or member.issym() or member.islnk():
                        raise RuntimeError('unsafe source archive')
                archive.extractall(build)
            mbed = build/'mbedtls-2.28.9'
        for name, text in stubs.items():
            (build/name).write_text(text, encoding='utf-8')
        output = build/'sdk-fixtures.json'
        code = '''import {generateKeyPairSync} from 'node:crypto';
import {writeFileSync} from 'node:fs';
import {encodeManifest,createSignedManifest} from MODULE;
const {privateKey,publicKey}=generateKeyPairSync('rsa',{modulusLength:2048});
const definitions=[
 {release_counter:2,model:100,target:'board-rev-a',version:'2.0',url:'https://updates.example/image.bin'},
 {release_counter:0xffffffff,model:0,target:'x'.repeat(47),version:'v'.repeat(31),url:'https://updates.example/'+ 'x'.repeat(231)}
];
const fixtures=definitions.map((fields,index)=>{
 const image=Buffer.from(Array.from({length:768+index},(_,i)=>i%256));
 const manifest=createSignedManifest(fields,image,privateKey);
 return {manifest,canonical_hex:encodeManifest(manifest).toString('hex'),image_hex:image.toString('hex')};
});
writeFileSync(OUTPUT,JSON.stringify({public_key:publicKey.export({type:'spki',format:'pem'}),fixtures}));
'''.replace('MODULE', json.dumps(module_uri)).replace('OUTPUT', json.dumps(node_path(output)))
        subprocess.run([node, '--input-type=module', '-e', code], check=True)
        fixture = json.loads(output.read_text())
        declarations = '#include <stddef.h>\n' + 'static const char fixture_public_key[] = '+json.dumps(fixture['public_key'])+';\n'
        def byte_array(name, data):
            return 'static const unsigned char '+name+'[] = {'+','.join(map(str,data))+'};\n'
        for i, item in enumerate(fixture['fixtures']):
            canonical = bytes.fromhex(item['canonical_hex'])
            assert len(canonical) == 392
            declarations += byte_array(f'canonical_{i}', canonical)
            declarations += byte_array(f'image_{i}', bytes.fromhex(item['image_hex']))
            envelope = {'schema': 1, 'available': True, 'manifest': item['manifest']}
            declarations += f'static const char json_{i}[] = '+json.dumps(json.dumps(envelope,separators=(',',':')))+';\n'
        declarations += 'typedef struct { const char *json; const unsigned char *canonical, *image; size_t image_size; } contract_fixture_t;\n'
        declarations += 'static const contract_fixture_t fixtures[] = {\n'
        for i in range(len(fixture['fixtures'])):
            declarations += f'{{json_{i},canonical_{i},image_{i},sizeof image_{i}}},\n'
        declarations += '};\n'
        (build/'ota_contract_fixtures.h').write_text(declarations, encoding='ascii')
        exe = build/('sdk-ota-contract.exe' if os.name == 'nt' else 'sdk-ota-contract')
        command = [cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections',
                   '-I'+str(build), '-I'+str(PROJECT/'main'), '-I'+str(mbed/'include'), '-I'+str(cjson),
                   str(SDK/'test/ota-canonical.c'), str(PROJECT/'main/ota_manager.c'),
                   str(PROJECT/'main/ota_service.c'), str(cjson/'cJSON.c'),
                   *map(str, (mbed/'library').glob('*.c')), '-Wl,--gc-sections', '-o', str(exe)]
        if os.name == 'nt':
            command += ['-lws2_32']
        subprocess.run(command, check=True)
        subprocess.run([str(exe)], check=True)
        print('PASS Node-generated ephemeral signing key never persisted; real C wire parser verifies SDK fixtures', flush=True)


if __name__ == '__main__':
    main()
