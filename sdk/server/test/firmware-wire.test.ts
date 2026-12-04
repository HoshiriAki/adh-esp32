import test from 'node:test';
import assert from 'node:assert/strict';
import { decodeJson, ProtocolError, report as validateReport } from '../src/protocol.js';
import { report, transports } from './fixtures.js';

test('v1 report raw parser accepts exactly the four transport values without relabeling', () => {
  for (const transport of transports) {
    const body = report('a'.repeat(64), transport);
    const parsed = validateReport(decodeJson(Buffer.from(JSON.stringify(body))));
    assert.equal(parsed.status.transport, transport);
    assert.equal(parsed.status.rssiDbm, transport === 'wifi' ? -65 : null);
  }
  for (const transport of ['unknown', 'Ethernet', 'ETHERNET', 'ethernet ', '', null, 3]) {
    const body = report('a'.repeat(64));
    const raw = Buffer.from(JSON.stringify({...body, status: {...body.status, transport}}));
    assert.throws(() => validateReport(decodeJson(raw)), (error: unknown) =>
      error instanceof ProtocolError && error.status === 400);
  }
});

test('last operation preserves firmware unsigned coordinates, including rejected input', () => {
  // adh_local records all early returns; telemetry uses %u, not an 8-bit field.
  // Command issuance is still independently constrained to E100 10x4.
  const body = report('a'.repeat(64));
  body.status.operation.last = { row: 0xffffffff, column: 256, result: 'rejected', uptimeMs: '0' };
  assert.doesNotThrow(() => validateReport(body as unknown as Record<string, unknown>));
  body.status.operation.last.row = 0x100000000;
  assert.throws(() => validateReport(body as unknown as Record<string, unknown>));
});
