#!/usr/bin/env python3
"""Unsigned Node SDK -> actual firmware C JSON, canonical and SHA-256 checks.

Build sdk/server first (set SDK_OTA_DIST for an isolated SDK build's dist).
Requires Node22+, gcc, ESP-IDF cJSON via CJSON_DIR/IDF_PATH, and a local
mbedTLS 2.28 source tree via MBEDTLS_SOURCE (SHA-256 and zeroization only).
NODE_BINARY can also select Windows Node from WSL. No hardware is accessed.
"""
import ast
import hashlib
import json
import os
from pathlib import Path, PureWindowsPath
import shutil
import subprocess
import tempfile

PROJECT = Path(__file__).resolve().parents[1]
REPO = PROJECT.parents[2]
SDK = REPO / 'sdk/server'


def main():
    node = os.environ.get('NODE_BINARY') or shutil.which('node')
    cc = os.environ.get('CC') or shutil.which('gcc')
    if not node or not cc:
        raise SystemExit('Set NODE_BINARY to Node22+ and CC to a C11 compiler')
    module = (Path(os.environ.get('SDK_OTA_DIST', SDK/'dist'))/'src/ota.js').resolve()
    if not module.is_file():
        raise SystemExit('Build sdk/server first (dist/src/ota.js is required)')
    cjson = Path(os.environ.get('CJSON_DIR') or (Path(os.environ.get('IDF_PATH', ''))/'components/json/cJSON'))
    if not (cjson/'cJSON.c').is_file():
        raise SystemExit('Set CJSON_DIR or activate ESP-IDF before the cross-language test')
    mbed = Path(os.environ.get('MBEDTLS_SOURCE', ''))
    if not (mbed/'library/sha256.c').is_file():
        raise SystemExit('Set MBEDTLS_SOURCE to the existing mbedTLS 2.28 source directory')
    windows_node = os.name != 'nt' and str(node).lower().endswith('.exe')

    def node_path(path):
        return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip() if windows_node else str(path)

    module_uri = PureWindowsPath(node_path(module)).as_uri() if windows_node else module.as_uri()
    # Reuse the explicit ESP boundary stubs as data; neither import nor run the
    # ISP test, which has unrelated dependencies for its disabled ISP path.
    tree = ast.parse((PROJECT/'tests/test_ota_isp.py').read_text(encoding='utf-8'))
    stubs = next(ast.literal_eval(s.value) for s in tree.body if isinstance(s, ast.Assign)
                 and any(isinstance(t, ast.Name) and t.id == 'STUBS' for t in s.targets))
    with tempfile.TemporaryDirectory(prefix='adh-sdk-c-unsigned-contract-') as temp:
        build = Path(temp)
        for name, text in stubs.items():
            (build/name).write_text(text, encoding='utf-8')
        output = build/'sdk-unsigned-fixtures.json'
        code = r'''import assert from 'node:assert/strict';
import {writeFileSync} from 'node:fs';
import {encodeManifest,createManifest,decodeEspOtaManifest,OTA_MAX_IMAGE_BYTES} from MODULE;
const definitions = [
  {release_counter:1, model:9, target:'YN038-V1.1', version:'fixture.1', url:'https://updates.invalid/fixture.bin'},
  {release_counter:0xffffffff, model:0xffffffff, target:'x'.repeat(47),version:'v'.repeat(31),url:'https://updates.invalid/'+'x'.repeat(231)},
];
const fixtures = definitions.map((fields,index) => {
  const image = Buffer.alloc(index ? OTA_MAX_IMAGE_BYTES : 768);
  for (let i=0; i<image.length; i++) image[i]=(i+index)&255;
  const manifest = createManifest(fields,image);
  const raw = JSON.stringify(manifest);
  assert.deepEqual(decodeEspOtaManifest(Buffer.from(raw)),manifest);
  return {manifest,canonical_hex:encodeManifest(manifest).toString('hex'),seed:index};
});
const base = fixtures[0].manifest;
const manifest = JSON.stringify(base);
const patched = patch => JSON.stringify({...base,...patch});
const invalid = [
  patched({kind:2}), patched({kind:'1'}), patched({image_size:0}), patched({image_size:0x200001}),
  patched({image_size:1.5}), patched({release_counter:0}), patched({release_counter:0x100000000}),
  patched({model:0}), patched({model:'9'}), patched({model:0x100000000}),
  patched({target:''}), patched({target:'x'.repeat(48)}), patched({target:'bad value'}), patched({target:'x\n'}),
  patched({version:'v'.repeat(32)}), patched({version:'版本'}),
  patched({url:'http://updates.invalid/fixture.bin'}), patched({url:'https://updates.invalid'}),
  patched({url:'https://updates.invalid:443/fixture.bin'}), patched({url:'https://127.0.0.1/fixture.bin'}),
  patched({url:'https://updates.invalid//fixture.bin'}), patched({url:'https://updates.invalid/fixture.bin#x'}),
  patched({sha256:'f'.repeat(63)}), patched({sha256:'F'.repeat(64)}), patched({sha256:'f'.repeat(64)+'\n'}),
  patched({signature:'0'.repeat(512)}), patched({unexpected:true}), patched({sha256:undefined}),
  manifest.replace('"kind":1','"kind":1,"\\u006bind":1'), manifest.replace('"kind":1','"kind":01'),
  manifest.replace('"kind":1','"kind":+1'), manifest.replace('"kind":1','"kind":1.'),
  manifest.replace('"kind":1','"kind":1e999'), manifest.replace('YN038-V1.1','YN038-V1.1\\u0000hidden'),
  manifest.replace('YN038-V1.1','YN038-V1.1\\u001bhidden'),
];
for (const raw of invalid) assert.throws(()=>decodeEspOtaManifest(Buffer.from(raw)),raw);
writeFileSync(OUTPUT,JSON.stringify({fixtures,invalid}));
'''.replace('MODULE', json.dumps(module_uri)).replace('OUTPUT', json.dumps(node_path(output)))
        subprocess.run([node, '--input-type=module', '-e', code], check=True)
        fixture = json.loads(output.read_text(encoding='utf-8'))
        declarations = '#include <stddef.h>\n'

        def byte_array(name, data):
            return 'static const unsigned char '+name+'[] = {'+','.join(map(str,data))+'};\n'

        def c_string(value):
            # UTF-8 encoded to octal, so all bytes (including non-ASCII negative
            # cases) are preserved regardless of the C compiler source charset.
            return '"'+''.join(f'\\{byte:03o}' for byte in value.encode('utf-8'))+'"'

        for i, item in enumerate(fixture['fixtures']):
            canonical = bytes.fromhex(item['canonical_hex'])
            assert len(canonical) == 392
            declarations += byte_array(f'canonical_{i}', canonical)
            envelope = {'schema': 1, 'available': True, 'manifest': item['manifest']}
            declarations += f'static const char json_{i}[] = '+c_string(json.dumps(envelope,separators=(',',':')))+';\n'
        declarations += 'typedef struct { const char *json; const unsigned char *canonical; unsigned seed; } contract_fixture_t;\n'
        declarations += 'static const contract_fixture_t fixtures[] = {\n'
        for i, item in enumerate(fixture['fixtures']):
            declarations += f'{{json_{i},canonical_{i},{item["seed"]}}},\n'
        declarations += '};\nstatic const char * const invalid_json[] = {\n'
        invalid = ['{"schema":1,"available":true,"manifest":'+raw+'}' for raw in fixture['invalid']]
        invalid += ['{"schema":1,"available":true}', '{"schema":1,"available":false,"manifest":{}}',
                    '{"schema":1,"available":false,"extra":false}', '{"schema":1,"schema":1,"available":false}',
                    '{"schema":1,"available":false}trailing']
        declarations += ''.join(c_string(raw)+',\n' for raw in invalid)+'};\n'
        (build/'ota_contract_fixtures.h').write_text(declarations, encoding='ascii')
        exe = build/('sdk-ota-contract.exe' if os.name == 'nt' else 'sdk-ota-contract')
        command = [cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections',
                   '-I'+str(build), '-I'+str(PROJECT/'main'), '-I'+str(mbed/'include'), '-I'+str(cjson),
                   str(SDK/'test/ota-canonical.c'), str(PROJECT/'main/ota_manager.c'),
                   str(PROJECT/'main/ota_service.c'), str(cjson/'cJSON.c'), str(mbed/'library/sha256.c'),
                   str(mbed/'library/platform_util.c'), '-Wl,--gc-sections', '-lm', '-o', str(exe)]
        if os.name == 'nt':
            command += ['-lws2_32']
        subprocess.run(command, check=True)
        subprocess.run([str(exe)], check=True)
        for path in (module, output, build/'ota_contract_fixtures.h', exe):
            print(f'SHA256 {hashlib.sha256(path.read_bytes()).hexdigest()} {path.name}', flush=True)


if __name__ == '__main__':
    main()
