import test from 'node:test';
import assert from 'node:assert/strict';
import { report as validateReport } from '../src/protocol.js';
import { report } from './fixtures.js';

test('last operation preserves firmware unsigned coordinates, including rejected input', () => {
  // adh_local records all early returns; telemetry uses %u, not an 8-bit field.
  // Command issuance is still independently constrained to E100 10x4.
  const body = report('a'.repeat(64));
  body.status.operation.last = { row: 0xffffffff, column: 256, result: 'rejected', uptimeMs: '0' };
  assert.doesNotThrow(() => validateReport(body as unknown as Record<string, unknown>));
  body.status.operation.last.row = 0x100000000;
  assert.throws(() => validateReport(body as unknown as Record<string, unknown>));
});
