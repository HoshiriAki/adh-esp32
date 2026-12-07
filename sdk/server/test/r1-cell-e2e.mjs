// Local-only full-stack C/ML307 emulator ↔ SDK WebSocket integration.
import assert from 'node:assert/strict';
import { execFile, execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { createServer } from 'node:https';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { promisify } from 'node:util';
import { DeviceLinkV2, SqliteDeviceStore, nodeDeviceLinkV2Upgrade, staticDeviceAccessKeys } from '../dist/src/index.js';

const client = process.argv[2];
assert.ok(client, 'path to the real C client executable required');
const work = mkdtempSync(join(tmpdir(), 'adh-r1-cell-e2e-'));
const pem = join(work, 'cert.pem'), key = join(work, 'key.pem');
let ledger, server;
const sockets = new Set();
const principal = {deviceId:'r1-cell-sdk',siteId:'site-1',model:'YN038',hwRev:'rev-a'};
const access = Buffer.from('local-fixture-only-long-wss-key-2026');
const id = '01234567-89ab-cdef-0123-456789abcdef';
const eventId = '11111111111111111111111111111111-0000000000000001';
try {
  execFileSync(process.env.OPENSSL ?? 'openssl', ['req','-x509','-newkey','rsa:2048','-nodes','-keyout',key,
    '-out',pem,'-days','1','-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost'], {stdio:'ignore'});
  ledger = await SqliteDeviceStore.open(work);
  const sdk = new DeviceLinkV2({store:ledger,origin:'https://localhost',
    resolveAccessKey:staticDeviceAccessKeys([{principal,key:access}])});
  server = createServer({key:readFileSync(key),cert:readFileSync(pem)}, (_req, res) => { res.writeHead(404); res.end(); });
  server.on('connection', (s) => { sockets.add(s); s.once('close', () => sockets.delete(s)); });
  server.on('upgrade', nodeDeviceLinkV2Upgrade(sdk));
  await new Promise((resolve, reject) => {server.once('error', reject); server.listen(0, '127.0.0.1', resolve);});
  const address = server.address();
  assert.equal(address.address,'127.0.0.1');
  await sdk.issueCommand(principal,{id,siteId:principal.siteId,mappingVersion:'E100',holdMs:200,row:10,column:4,
    expiresAt:new Date(Date.now()+16000).toISOString()});
  const child = await promisify(execFile)(client, [String(address.port)], {
    timeout:20000, maxBuffer:262144, env:{...process.env,ML307_CA:pem},
  });
  process.stdout.write(child.stdout);
  process.stderr.write(child.stderr);
  const c = await ledger.transaction(principal, tx => tx.getCommand(id));
  assert.equal(c.state,'terminal'); assert.equal(c.outcome,'not_sent'); assert.equal(c.link.mechanicalConfirmed,false);
  assert.equal((await ledger.transaction(principal,tx=>tx.getEvent(eventId))).id,eventId);
  await ledger.close();
  ledger = await SqliteDeviceStore.open(work);
  const outbox = await ledger.readOutbox(principal);
  assert.deepEqual(outbox.map(({kind,id})=>[kind,id]), [['event',eventId],['result',id]]);
  console.log('SDK durable commit verified after reopen: one event + one NOT_SENT result; no physical operation');
} finally {
  if (server) { for (const s of sockets) s.destroy(); await new Promise(r=>server.close(r)); }
  if (ledger) await ledger.close();
  rmSync(work,{recursive:true,force:true});
}
