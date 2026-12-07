import test from 'node:test';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import {
  assertSameOriginImageUrl, createManifest, decodeEspOtaManifest, encodeManifest,
  OTA_MANIFEST_WIRE_SIZE, OTA_MAX_IMAGE_BYTES, parseEspOtaManifest, type EspOtaManifest,
} from '../src/ota.js';

const base: EspOtaManifest = {
  kind: 1, release_counter: 0x01020304, image_size: 258, model: 9,
  target: 'YN038-V1.1', version: '1.2.3', url: 'https://device.example/fw.bin',
  sha256: Buffer.from(Array.from({ length: 32 }, (_, i) => i)).toString('hex'),
};
const raw = JSON.stringify(base);

test('canonical layout is exactly C ADHUPD1 / BE u32 / fixed NUL fields / digest', () => {
  const bytes = encodeManifest(base);
  assert.equal(OTA_MANIFEST_WIRE_SIZE, 392);
  assert.equal(bytes.length, 392);
  assert.equal(bytes.subarray(0, 24).toString('hex'), '414448555044310000000001010203040000010200000009');
  for (const [offset, capacity, value] of [[24, 48, base.target], [72, 32, base.version], [104, 256, base.url]] as const) {
    assert.equal(bytes.subarray(offset, offset + value.length).toString('ascii'), value);
    assert.deepEqual(bytes.subarray(offset + value.length, offset + capacity), Buffer.alloc(capacity - value.length));
  }
  assert.equal(bytes.subarray(360).toString('hex'), base.sha256);
  const max = encodeManifest({ ...base, release_counter: 0xffffffff, image_size: OTA_MAX_IMAGE_BYTES, model: 0xffffffff,
    target: 'x'.repeat(47), version: 'v'.repeat(31), url: 'https://device.example/' + 'x'.repeat(232) });
  assert.equal(max.readUInt32BE(12), 0xffffffff);
  assert.equal(max.readUInt32BE(16), OTA_MAX_IMAGE_BYTES);
  assert.equal(max.readUInt32BE(20), 0xffffffff);
});

test('manifest rejects extra, missing, mistyped and out-of-bounds fields; returns a frozen copy', () => {
  const invalid = [
    { kind: 2 }, { kind: '1' }, { release_counter: 0 }, { release_counter: 0x100000000 },
    { image_size: 0 }, { image_size: 1.5 }, { image_size: OTA_MAX_IMAGE_BYTES + 1 },
    { model: 0 }, { model: -1 }, { model: NaN }, { model: '9' }, { model: 0x100000000 },
    { target: '' }, { target: 'x'.repeat(48) }, { target: 'bad value' }, { target: 'bad\0suffix' }, { target: 'value\n' },
    { version: 'v'.repeat(32) }, { version: '版本1' }, { url: 'https://' }, { url: 'https://device.example' },
    { url: 'http://device.example/a' }, { url: 'https://device.example/a#fragment' },
    { url: 'https://device.example/@secret' }, { url: 'https://device.example/\\evil' },
    { url: 'https://device.example:443/fw' }, { url: 'https://device.example//fw' }, { url: 'https://127.0.0.1/fw' },
    { sha256: base.sha256.toUpperCase() }, { sha256: '0'.repeat(63) }, { sha256: '0'.repeat(64) + '\n' },
    { signature: '0'.repeat(512) }, { publisher: 'external' },
  ];
  for (const patch of invalid) {
    assert.throws(() => parseEspOtaManifest({ ...base, ...patch }));
    assert.throws(() => encodeManifest({ ...base, ...patch } as EspOtaManifest));
  }
  for (const key of Object.keys(base)) assert.throws(() => parseEspOtaManifest(Object.fromEntries(Object.entries(base).filter(([k]) => k !== key))));
  for (const other of [null, [], 1, { schema: 1, available: true, manifest: base }]) assert.throws(() => parseEspOtaManifest(other));
  const copy = parseEspOtaManifest(base);
  assert(Object.isFrozen(copy)); assert.notEqual(copy, base); assert.deepEqual(copy, base);
});

test('raw manifest JSON rejects duplicates, NUL, malformed tokens, overlength and trailing bytes', () => {
  assert.deepEqual(decodeEspOtaManifest(Buffer.from(raw)), base);
  for (const invalid of [raw.replace('"kind":1', '"kind":1,"\\u006bind":1'), raw.replace('"kind":1', '"kind":01'),
    raw.replace('"kind":1', '"kind":+1'), raw.replace('"kind":1', '"kind":1.'), raw + 'x',
    raw.replace(base.target, base.target + '\\u0000evil'), raw + '\0hidden', '\ufeff' + raw, raw + ' '.repeat(3072)])
    assert.throws(() => decodeEspOtaManifest(Buffer.from(invalid)), invalid);
  assert.throws(() => decodeEspOtaManifest(Buffer.from([0xff])));
});

test('createManifest derives exact size and independent SHA-256, not caller-claimed metadata', () => {
  const image = Buffer.from('temporary test image\0binary', 'utf8');
  const fields = { release_counter: 1, model: 9, target: base.target, version: base.version, url: base.url };
  const manifest = createManifest(fields, image);
  assert.equal(manifest.image_size, image.length);
  assert.equal(manifest.sha256, createHash('sha256').update(image).digest('hex'));
  assert.equal(manifest.image_size, image.length);
  assert(Object.isFrozen(manifest));
  image.fill(0);
  assert.notEqual(manifest.sha256, createHash('sha256').update(image).digest('hex'));
  assert.equal(createManifest(fields, Buffer.alloc(OTA_MAX_IMAGE_BYTES)).image_size, OTA_MAX_IMAGE_BYTES);
  for (const bytes of [Buffer.alloc(0), Buffer.alloc(OTA_MAX_IMAGE_BYTES + 1)])
    assert.throws(() => createManifest(fields, bytes));
  assert.throws(() => createManifest({ ...fields, sha256: base.sha256 } as typeof fields, image));
});

test('same-origin image URL uses literal firmware boundary, not relaxed URL normalization', () => {
  assert.doesNotThrow(() => assertSameOriginImageUrl(base.url, 'https://device.example'));
  for (const url of ['https://device.example.evil/fw', 'https://device.example:443/fw',
    'https://evil.example/fw', 'https://device.example', 'https://device.example/fw#x',
    'https://device.example/@x', 'https://device.example/\\evil', 'https://device.example//fw'])
    assert.throws(() => assertSameOriginImageUrl(url, 'https://device.example'));
  for (const origin of ['http://device.example', 'https://device.example:443', 'https://device.example/path', 'https://127.0.0.1'])
    assert.throws(() => assertSameOriginImageUrl(base.url, origin));
});
