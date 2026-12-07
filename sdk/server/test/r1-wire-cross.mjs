// Run after the TS build: node test/r1-wire-cross.mjs <C bridge executable> [...launcher args]
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHmac, randomBytes } from 'node:crypto';
import { DeviceLinkV2, MemoryDemoStore, decodeDeviceLink, deviceLinkTranscript, staticDeviceAccessKeys } from '../dist/src/index.js';

const [binary,...args]=process.argv.slice(2);
assert.ok(binary,'path to C bridge executable (or launcher) required');
const now=Date.UTC(2031,0,1),bootId='d'.repeat(32),generation=4294967295;
const p={deviceId:'gateway-1',siteId:'site-1',model:'YN038',hwRev:'rev-a'};
const id=()=>randomBytes(16).toString('hex');
const secret=Buffer.from('host-cross-test-fixture-only');
const store=new MemoryDemoStore();
const sdk=new DeviceLinkV2({origin:'https://localhost',store,clock:()=>now,resolveAccessKey:staticDeviceAccessKeys([{principal:p,key:secret}])});
let sessionId='',closed=null;
const wires=[];
const peer=sdk.attachTransport({send:bytes=>{wires.push(bytes);return true;},close:code=>{closed=code;}});
assert.ok(peer);
const make=(type,payload,correlationId='')=>({v:2,type,id:id(),deviceId:p.deviceId,bootId,generation,sessionId,createdAtMs:now,expiresAtMs:now+15000,correlationId,payload});
const raw=m=>Buffer.from(JSON.stringify(m));
const next=type=>{const bytes=wires.shift();assert.ok(bytes);const dto=decodeDeviceLink(bytes);assert.equal(dto.type,type);return [dto,bytes];};
try {
 const nonce='b'.repeat(32);
 const {siteId,model,hwRev}=p;
 await peer.receive(raw(make('HELLO',{siteId,model,hwRev,clientNonce:nonce})));
 const [challenge]=next('CHALLENGE');sessionId=challenge.sessionId;
 const value=deviceLinkTranscript(p.deviceId,siteId,bootId,generation,sessionId,nonce,challenge.payload.serverNonce);
 await peer.receive(raw(make('AUTH_PROOF',{mac:createHmac('sha256',secret).update(value).digest('hex')},challenge.id)));
 next('SESSION_ESTABLISHED');await peer.receive(raw(make('SYNC',{pendingCommandId:''})));next('SYNC_RESULT');
 await peer.receive(raw(make('READY',{})));
 const commandId='00000000-0000-0000-0000-000000000042';
 await sdk.issueCommand(p,{id:commandId,siteId,mappingVersion:'E100',holdMs:200,row:10,column:4,expiresAt:new Date(now+17000).toISOString()});
 const [delivery,bytes]=next('COMMAND_DELIVERY');
 const invoke=input=>spawnSync(binary,args,{input,timeout:10000,maxBuffer:1024*1024});
 const c=invoke(bytes);assert.equal(c.error,undefined);assert.equal(c.status,0,c.stderr?.toString());
 const expected=deviceLinkTranscript(p.deviceId,siteId,bootId,generation,sessionId,nonce,'a'.repeat(32));
 assert.deepEqual(c.stdout.subarray(0,expected.length),expected);
 const receipt=c.stdout.subarray(expected.length);const decoded=decodeDeviceLink(receipt);
 assert.equal(decoded.type,'COMMAND_RECEIVED');assert.equal(decoded.correlationId,delivery.id);assert.equal(decoded.payload.commandId,commandId);
 await peer.receive(receipt);assert.equal(closed,null);
 const persisted=await store.transaction(p,tx=>tx.getCommand(commandId));assert.equal(persisted?.link?.stage,'received');
 for(const patch of [{column:5},{idempotencyKey:'wrong'},{expiresAtMs:now+17001},{mechanicalConfirmed:true}]){
  const invalid=invoke(raw({...delivery,payload:{...delivery.payload,...patch}}));assert.equal(invalid.error,undefined);assert.equal(invalid.status,8);
 }
 const unknown=invoke(raw({...delivery,v:3}));assert.equal(unknown.error,undefined);assert.equal(unknown.status,7);
 const tooLong=invoke(Buffer.concat([bytes,Buffer.alloc(4097-bytes.length,32)]));assert.equal(tooLong.error,undefined);assert.equal(tooLong.status,7);
 console.log('PASS: SDK durable COMMAND_DELIVERY -> actual ESP32 r1_wire parser -> actual C COMMAND_RECEIVED -> committed SDK receipt; transcript matches exactly; 6 C negative controls rejected');
} finally {peer.ended();}
