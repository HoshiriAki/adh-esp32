import test from 'node:test';
import assert from 'node:assert/strict';
import { DeviceOtaCatalog, DeviceImageServer, createManifest, type EspOtaManifest } from '../src/index.js';

const origin = 'https://updates.example';
const board = { target: 'YN038-V1.1', model: 0x0009 };
// These are opaque fixture identifiers, not an input to board derivation.
const principal = { siteId: 'fixture-site', deviceId: 'one', model: 'inventory-model', hwRev: 'inventory-rev' };
const other = { ...principal, deviceId: 'two' };
const fields = { ...board, release_counter: 1, version: 'fixture.1', url: origin + '/ota/fixture.bin' };
const path = '/ota/fixture.bin';

test('catalog copies provisioning and bytes, pins one release per URL, only serves explicitly assigned principals', () => {
  const provision = { principal: { ...principal }, ...board };
  const catalog = new DeviceOtaCatalog(origin, [provision, { principal: other, ...board }]);
  provision.principal.deviceId = 'mutated'; provision.model = 1;
  const bytes = Buffer.from('fixture');
  assert.throws(() => catalog.register({ ...principal, hwRev: 'wrong' }, fields, bytes), /absent/);
  assert.throws(() => catalog.register(principal, { ...fields, target: 'not-the-board' }, bytes), /mismatch/);
  assert.throws(() => catalog.register(principal, { ...fields, model: 1 }, bytes), /mismatch/);
  for (const url of [fields.url + '?query', origin + '/ota/%66ixture.bin', origin + '/ota/../fixture.bin',
    origin + '/api/device/v1/firmware/manifest', 'https://wrong.example' + path]) {
    assert.throws(() => catalog.register(principal, { ...fields, url }, bytes));
  }
  const manifest = catalog.register(principal, fields, bytes);
  bytes[0] = 0x78;
  assert.equal(catalog.image(principal, path)?.bytes[0], 0x66);
  assert.equal(catalog.image(other, path), null);
  assert.equal(catalog.forAnnouncement(other, manifest), null);
  assert.equal(catalog.forAnnouncement(principal, { ...manifest, sha256: 'f'.repeat(64) }), null);
  assert.throws(() => catalog.register(other, fields, bytes), /immutable/);
  assert.throws(() => catalog.register(other, { ...fields, release_counter: 2 }, Buffer.from('fixture')), /immutable/);
  assert.equal(catalog.register(other, fields, Buffer.from('fixture')), manifest);
  assert.equal(catalog.forAnnouncement(other, { ...manifest }), manifest);
  const served = catalog.image(other, path)!; served.bytes[0] = 0;
  assert.equal(catalog.image(principal, path)?.bytes[0], 0x66);
});

test('R1 image response independently rejects truncated, oversized or same-length corrupt bytes', async () => {
  // A fault-injecting catalog, only to exercise independent verification at the HTTPS boundary.
  const original = Buffer.from('fixture'); let bytes: Uint8Array = original;
  let manifest: EspOtaManifest = createManifest(fields, original);
  class FaultyCatalog extends DeviceOtaCatalog {
    override image() { return { bytes, manifest }; }
  }
  const ota = new FaultyCatalog(origin, [{ principal, ...board }]);
  const server = new DeviceImageServer({ origin, authenticate: async () => principal, ota });
  assert.throws(() => new DeviceImageServer({ origin: 'https://wrong.example', authenticate: async () => principal, ota }), /ota_origin_mismatch/);
  const get = () => server.handle({ method: 'GET', path, authorization: 'Bearer fixture', body: Buffer.alloc(0) });
  for (const invalid of ['fixtur', 'fixture+', 'Fixture']) {
    bytes = Buffer.from(invalid);
    const response = await get(); assert.equal(response.status, 500);
    assert.match(Buffer.from(response.body).toString(), /image_integrity/);
  }
  bytes = original; manifest = createManifest({ ...fields, url: origin + '/wrong.bin' }, original);
  assert.equal((await get()).status, 500);
  manifest = createManifest(fields, original);
  assert.equal((await get()).status, 200);
});
