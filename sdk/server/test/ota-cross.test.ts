import test from 'node:test';
import assert from 'node:assert/strict';
import { createHash, generateKeyPairSync } from 'node:crypto';
import {
  assertSameOriginImageUrl, createSignedManifest, encodeManifest, OTA_MANIFEST_WIRE_SIZE,
  parseEspOtaManifest, signManifest, verifyManifest, type EspOtaManifestUnsigned,
} from '../src/ota.js';

const base: EspOtaManifestUnsigned = {
  kind: 1, release_counter: 0x01020304, image_size: 258, model: 9,
  target: 'YN038.rev-a', version: '1.2.3', url: 'https://device.example/fw.bin',
  sha256: Buffer.from(Array.from({ length: 32 }, (_, i) => i)).toString('hex'),
};
const pair = generateKeyPairSync('rsa', { modulusLength: 2048 });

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
  assert.equal(encodeManifest({ ...base, release_counter: 0xffffffff, image_size: 0xffffffff, model: 0 }).readUInt32BE(12), 0xffffffff);
});

test('canonical rejects ambiguous strings, numeric overflow and non-ESP kind', () => {
  const invalid = [
    { kind: 2 }, { release_counter: 0 }, { release_counter: 0x100000000 },
    { image_size: 0 }, { image_size: 1.5 }, { model: -1 }, { model: NaN },
    { target: '' }, { target: 'x'.repeat(48) }, { target: 'bad value' }, { target: 'bad\0suffix' },
    { version: 'v'.repeat(32) }, { version: '版本1' }, { url: 'https://' },
    { url: 'http://device.example/a' }, { url: 'https://device.example/a#fragment' },
    { url: 'https://device.example/@secret' }, { url: 'https://device.example/\\evil' },
    { sha256: base.sha256.toUpperCase() }, { sha256: '0'.repeat(63) },
  ];
  for (const patch of invalid)
    assert.throws(() => encodeManifest({ ...base, ...patch } as EspOtaManifestUnsigned));
  assert.equal(encodeManifest({ ...base, target: 'x'.repeat(47), version: 'v'.repeat(31),
    url: 'https://device.example/' + 'x'.repeat(232) }).length, 392);
});

test('real injected RSA PKCS1 v1.5 SHA256 signs canonical bytes and rejects tamper', () => {
  const signed = signManifest(base, pair.privateKey);
  assert.equal(signed.signature.length, 512);
  assert(Object.isFrozen(signed));
  assert(verifyManifest(signed, pair.publicKey));
  assert.deepEqual(encodeManifest(signed), encodeManifest(base));
  for (const patch of [{ release_counter: 2 }, { image_size: 259 }, { model: 10 },
    { target: 'other' }, { version: '1.2.4' }, { url: 'https://device.example/other' },
    { sha256: 'a'.repeat(64) }, { signature: '0'.repeat(512) }])
    assert.equal(verifyManifest({ ...signed, ...patch }, pair.publicKey), false);
  const other = generateKeyPairSync('rsa', { modulusLength: 2048 });
  assert.equal(verifyManifest(signed, other.publicKey), false);
  const pem = pair.privateKey.export({ type: 'pkcs8', format: 'pem' });
  assert.equal(signManifest(base, pem).signature, signed.signature); // deterministic PKCS1 v1.5
});

test('weak/EC/RSA-PSS-only release keys and malformed signatures are rejected', () => {
  const weak = generateKeyPairSync('rsa', { modulusLength: 1024 });
  const ec = generateKeyPairSync('ec', { namedCurve: 'prime256v1' });
  const pss = generateKeyPairSync('rsa-pss', { modulusLength: 2048 });
  for (const key of [weak.privateKey, ec.privateKey, pss.privateKey, pair.publicKey])
    assert.throws(() => signManifest(base, key));
  const signed = signManifest(base, pair.privateKey);
  for (const signature of ['', '0'.repeat(511), '0'.repeat(1026), 'F'.repeat(512)])
    assert.throws(() => parseEspOtaManifest({ ...signed, signature }));
  assert.throws(() => parseEspOtaManifest({ ...signed, unexpected: true }));
  assert.equal(verifyManifest({ ...signed, signature: 'not hex' }, pair.publicKey), false);
});

test('image helper binds exact bytes and current slot, without reading a key file', () => {
  const image = Buffer.from('temporary test image\0binary', 'utf8');
  const signed = createSignedManifest({ release_counter: 3, model: 9, target: base.target,
    version: base.version, url: base.url }, image, pair.privateKey);
  assert.equal(signed.image_size, image.length);
  assert.equal(signed.sha256, createHash('sha256').update(image).digest('hex'));
  assert(verifyManifest(signed, pair.publicKey));
  for (const bytes of [Buffer.alloc(0), Buffer.alloc(0x200001)])
    assert.throws(() => createSignedManifest(base, bytes, pair.privateKey));
});

test('same-origin image URL uses literal firmware boundary, not relaxed URL normalization', () => {
  assert.doesNotThrow(() => assertSameOriginImageUrl(base.url, 'https://device.example'));
  for (const url of ['https://device.example.evil/fw', 'https://device.example:443/fw',
    'https://evil.example/fw', 'https://device.example', 'https://device.example/fw#x',
    'https://device.example/@x', 'https://device.example/\\evil'])
    assert.throws(() => assertSameOriginImageUrl(url, 'https://device.example'));
  for (const origin of ['http://device.example', 'https://device.example:443', 'https://device.example/path'])
    assert.throws(() => assertSameOriginImageUrl(base.url, origin));
});
