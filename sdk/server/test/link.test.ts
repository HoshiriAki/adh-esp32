import test from 'node:test';
import assert from 'node:assert/strict';
import { createHmac, randomBytes } from 'node:crypto';
import {
 DeviceLinkV2, MemoryDemoStore, staticDeviceAccessKeys, encodeDeviceLink, decodeDeviceLink, deviceLinkTranscript,
 createManifest, DeviceImageServer, DeviceOtaCatalog, DeviceServer, staticBearerAuth,
 type DeviceLinkEnvelope, type DeviceStore, type Command, type JsonObject,
} from '../src/index.js';

const p={deviceId:'gw-1',siteId:'site-1',model:'YN038',hwRev:'rev-a'};
const key=Buffer.from('fixture-only-device-access-key','ascii');
const id=()=>randomBytes(16).toString('hex');
const boot='c'.repeat(32), now=Date.UTC(2031,0,1);
const cmd=(n:number,offset=n):Command=>({id:`00000000-0000-0000-0000-${String(n).padStart(12,'0')}`,siteId:p.siteId,mappingVersion:'E100',holdMs:200,row:10,column:4,expiresAt:new Date(now+10000+offset).toISOString()});
const e={eventId:`${boot}-0000000000000001`,sequence:'1',type:4,uptimeMs:'123',payloadHex:'7b7d'};
const create=(store:DeviceStore,clock=()=>now,maxPendingCommands=64)=>new DeviceLinkV2({origin:'https://localhost',store,clock,maxPendingCommands,retryMs:250,resolveAccessKey:staticDeviceAccessKeys([{principal:p,key}])});
class Peer {
 messages:DeviceLinkEnvelope[]=[];
 closeCode?:number;
 session='';nonce=id();
 link:NonNullable<ReturnType<DeviceLinkV2['attachTransport']>>;
 constructor(sdk:DeviceLinkV2,readonly generation=1,readonly bootId=boot,readonly clock=()=>now){
  const link=sdk.attachTransport({send:raw=>{this.messages.push(decodeDeviceLink(raw));return true;},close:code=>{this.closeCode=code;}});
  assert.ok(link);this.link=link;
 }
 message(type:string,payload:JsonObject={},correlationId='',patch:Partial<DeviceLinkEnvelope>={}):DeviceLinkEnvelope{
  return {v:2,type,id:id(),deviceId:p.deviceId,bootId:this.bootId,generation:this.generation,sessionId:this.session,createdAtMs:this.clock(),expiresAtMs:this.clock()+15000,correlationId,payload,...patch};
 }
 async send(type:string,payload:JsonObject={},corr='',patch:Partial<DeviceLinkEnvelope>={}){
  const m=this.message(type,payload,corr,patch);await this.link.receive(encodeDeviceLink(m));return m;
 }
 take(type:string):DeviceLinkEnvelope{const m=this.messages.shift();assert.ok(m);assert.equal(m.type,type);return m;}
 async authenticate(proofKey=key){
  const h=await this.send('HELLO',{siteId:p.siteId,model:p.model,hwRev:p.hwRev,clientNonce:this.nonce});
  const chal=this.take('CHALLENGE');assert.equal(chal.correlationId,h.id);this.session=chal.sessionId;assert.match(String(chal.payload.serverNonce),/^[0-9a-f]{32}$/);
  // Compute independently using the literal firmware transcript, not the SDK helper.
  const transcript=`adh-wss-v2\n${p.deviceId}\n${p.siteId}\n${this.bootId}\n${this.generation}\n${this.session}\n${this.nonce}\n${chal.payload.serverNonce}\n`;
  const mac=createHmac('sha256',proofKey).update(transcript,'ascii').digest('hex');
  const proof=await this.send('AUTH_PROOF',{mac},chal.id);
  if(!this.closeCode){const result=this.take('SESSION_ESTABLISHED');assert.equal(result.correlationId,proof.id);assert.equal(Object.keys(result.payload).length,0);}
 }
 async sync(pendingCommandId=''){
  const sync=await this.send('SYNC',{pendingCommandId});const result=this.take('SYNC_RESULT');
  assert.equal(result.correlationId,sync.id);assert.equal(Object.keys(result.payload).length,0);
 }
 async ready(pending=''){await this.authenticate();await this.sync(pending);await this.send('READY');}
 end(){this.link.ended();}
}
function gate(){let resolve!:()=>void;const promise=new Promise<void>(r=>{resolve=r;});return {promise,resolve};}

function controlledStore(){
 const store=new MemoryDemoStore();
 let next:{entered:ReturnType<typeof gate>;release:ReturnType<typeof gate>;fail:boolean}|undefined;
 const controlled:DeviceStore={transaction: (p,work)=>store.transaction(p,async tx=>{
  const paused=next;next=undefined;const result=await work(tx);
  if(paused){paused.entered.resolve();await paused.release.promise;if(paused.fail)throw new Error('test commit failed');}
  return result;
 })};
 return {store,controlled,pause(fail=false){const q={entered:gate(),release:gate(),fail};next=q;return q;}};
}

test('READY is the only activation boundary; concurrent event/result ACK and candidate fencing',async()=>{
 const s=new MemoryDemoStore(), sdk=create(s), active=new Peer(sdk,7), candidate=new Peer(sdk,8);
 try{
  await sdk.issueCommand(p,cmd(1));await active.authenticate();await active.sync();assert.deepEqual(active.messages,[]);
  await active.send('READY');const delivery=active.take('COMMAND_DELIVERY');
  assert.equal(delivery.correlationId,'');assert.deepEqual({...delivery.payload},{commandId:cmd(1).id,idempotencyKey:cmd(1).id,siteId:p.siteId,mappingVersion:'E100',holdMs:200,row:10,column:4,expiresAtMs:now+10001});
  assert.equal((await s.transaction(p,tx=>tx.getCommand(cmd(1).id)))?.state,'issued');
  await active.send('COMMAND_ACCEPTED',{commandId:cmd(1).id},delivery.id);
  await active.send('COMMAND_RECEIVED',{commandId:cmd(1).id},delivery.id); // cannot regress accepted
  await candidate.authenticate();await candidate.sync(cmd(1).id);assert.deepEqual(candidate.messages,[]);assert.equal(active.closeCode,undefined);
  await sdk.issueCommand(p,cmd(2));assert.deepEqual(active.messages,[]);
  const eventMsg=await active.send('EVENT',e);assert.equal(active.take('EVENT_ACK').correlationId,eventMsg.id);
  await candidate.send('READY');assert.equal(active.closeCode,1008);assert.deepEqual(candidate.messages,[]);
  await active.send('COMMAND_RESULT',{commandId:cmd(1).id,outcome:'unknown',mechanicalConfirmed:false});
  assert.equal((await s.transaction(p,tx=>tx.getCommand(cmd(1).id)))?.link?.stage,'accepted');
  const result=await candidate.send('COMMAND_RESULT',{commandId:cmd(1).id,outcome:'accepted',mechanicalConfirmed:false});
  const resultAck=candidate.take('RESULT_ACK');assert.equal(resultAck.correlationId,result.id);
  assert.deepEqual({...resultAck.payload},{commandId:cmd(1).id,outcome:'accepted'});
  assert.equal(candidate.take('COMMAND_DELIVERY').payload.commandId,cmd(2).id);
  const duplicate=await candidate.send('EVENT',e);assert.equal(candidate.take('EVENT_ACK').correlationId,duplicate.id);
 }finally{active.end();candidate.end();}
});

test('RESULT_ACK and EVENT_ACK do not escape a pending or failed commit; lost ACK/restart deduplication',async()=>{
 const {store,controlled,pause}=controlledStore();const sdk=create(controlled);const device=new Peer(sdk);
 try{
  await device.ready();await sdk.issueCommand(p,cmd(1));device.take('COMMAND_DELIVERY');
  const r={commandId:cmd(1).id,outcome:'unknown',mechanicalConfirmed:false};
  let barrier=pause();let send=device.send('COMMAND_RESULT',r);await barrier.entered.promise;assert.deepEqual(device.messages,[]);barrier.release.resolve();await send;
  device.take('RESULT_ACK');device.end(); // simulate losing the result ACK on the device
  const restarted=create(controlled);const restored=new Peer(restarted,2);
  try{
   await restored.ready(cmd(1).id);await restored.send('COMMAND_RESULT',r);restored.take('RESULT_ACK');
   await restarted.issueCommand(p,cmd(2));assert.deepEqual(restored.messages,[]); // UNKNOWN hold
   barrier=pause(true);send=restored.send('EVENT',e);await barrier.entered.promise;assert.deepEqual(restored.messages,[]);barrier.release.resolve();await send;
   assert.equal(restored.closeCode,1011);assert.equal(await store.transaction(p,tx=>tx.getEvent(e.eventId)),undefined);
  }finally{restored.end();}
  const rebooted=new Peer(create(controlled),1,'d'.repeat(32));
  try{
   await rebooted.ready();const msg=await rebooted.send('EVENT',e);assert.equal(rebooted.take('EVENT_ACK').correlationId,msg.id);
   await rebooted.send('EVENT',{...e,payloadHex:'00'});assert.equal(rebooted.closeCode,1008);
  }finally{rebooted.end();}
 }finally{device.end();}
});

test('lost receipt produces push retry with immutable payload; cancel does not fabricate an issued result',async()=>{
 const s=new MemoryDemoStore(), sdk=create(s), peer=new Peer(sdk);
 try{
  await peer.ready();await sdk.issueCommand(p,cmd(1));const first=peer.take('COMMAND_DELIVERY');
  await new Promise<void>(resolve=>setTimeout(resolve,350));const second=peer.take('COMMAND_DELIVERY');
  assert.notEqual(first.id,second.id);assert.deepEqual(first.payload,second.payload);assert.equal(first.expiresAtMs,second.expiresAtMs);
  await peer.send('COMMAND_STATE',{commandId:cmd(1).id,state:'deferred'},second.id);
  await sdk.cancelCommand(p,cmd(1).id);const c=peer.take('COMMAND_CANCEL');assert.deepEqual({...c.payload},{commandId:cmd(1).id});
  await peer.send('COMMAND_STATE',{commandId:cmd(1).id,state:'cancel_refused'},c.id);
  assert.equal((await s.transaction(p,tx=>tx.getCommand(cmd(1).id)))?.outcome,undefined);
  await peer.send('COMMAND_RESULT',{commandId:cmd(1).id,outcome:'not_sent',mechanicalConfirmed:false});peer.take('RESULT_ACK');
  await peer.send('COMMAND_RESULT',{commandId:cmd(1).id,outcome:'accepted',mechanicalConfirmed:false});assert.equal(peer.closeCode,1008);assert.deepEqual(peer.messages,[]);
 }finally{peer.end();}
});

test('bad proof, replayed nonce, stale generation and retired boot cannot fence the active link',async()=>{
 const sdk=create(new MemoryDemoStore()), active=new Peer(sdk,2), bad=new Peer(sdk,3), replay=new Peer(sdk,3), stale=new Peer(sdk,1), reboot=new Peer(sdk,1,'d'.repeat(32)), oldBoot=new Peer(sdk,4);
 try{
  await active.ready();await bad.authenticate(Buffer.from('wrong fixture key'));assert.equal(bad.closeCode,1008);
  replay.nonce=active.nonce;await replay.authenticate();assert.equal(replay.closeCode,1008);
  await stale.ready();assert.equal(stale.closeCode,1008);assert.equal(active.closeCode,undefined);
  await reboot.ready();assert.equal(active.closeCode,1008);assert.equal(reboot.closeCode,undefined);
  await oldBoot.ready();assert.equal(oldBoot.closeCode,1008);assert.equal(reboot.closeCode,undefined);
 }finally{for(const a of [active,bad,replay,stale,reboot,oldBoot])a.end();}
});

test('expiry watermark, bounded pending queue and explicit legacy isolation',async()=>{
 const s=new MemoryDemoStore(), sdk=create(s,()=>now,1);const legacy=new DeviceServer({origin:'https://localhost',store:s,clock:()=>now,authenticate:staticBearerAuth([{token:'fixture',principal:{...p,protocol:0}}])});
 const request=(path:string)=>({path,method:'POST',authorization:'Bearer fixture',contentType:'application/json',body:Buffer.from('{}')});
 await sdk.issueCommand(p,cmd(1));await assert.rejects(sdk.issueCommand(p,cmd(2)),/link_queue_full/);
 const polled=await legacy.handle(request('/api/lockers/gateway/site-1/poll'));assert.equal(polled.body.toString(),'{"command":null}');
 await assert.rejects(legacy.issueCommand(p,cmd(1)),/command_immutable/);
 await sdk.cancelCommand(p,cmd(1).id);assert.equal((await s.transaction(p,tx=>tx.getCommand(cmd(1).id)))?.outcome,'not_sent');
 await assert.rejects(sdk.issueCommand(p,cmd(2,0)),/link_expiry_watermark/);
 const image=new DeviceImageServer({origin:'https://localhost',authenticate:async()=>p});
 assert.equal((await image.handle(request('/api/lockers/gateway/site-1/poll'))).status,405);
 let later=now;const expired=create(s,()=>later);await expired.issueCommand(p,cmd(2));later=now+11000;
 const peer=new Peer(expired,1,boot,()=>later);
 try{await peer.ready();assert.deepEqual(peer.messages,[]);assert.equal((await s.transaction(p,tx=>tx.getCommand(cmd(2).id)))?.state,'queued');}finally{peer.end();}
});

test('cutover can reconcile a synchronized legacy issued UUID, never deliver it on v2',async()=>{
 const s=new MemoryDemoStore(), sdk=create(s);
 const legacy=new DeviceServer({origin:'https://localhost',store:s,clock:()=>now,authenticate:staticBearerAuth([{token:'migration-fixture',principal:{...p,protocol:0}}])});
 const active=new Peer(sdk,1), unknown=new Peer(sdk,2), queued=new Peer(sdk,3), migrated=new Peer(sdk,4);
 try{
  await active.ready();
  await legacy.issueCommand(p,cmd(1));
  for(const [peer,claimed] of [[unknown,cmd(42).id],[queued,cmd(1).id]] as const){
   await peer.authenticate();await peer.send('SYNC',{pendingCommandId:claimed});
   assert.equal(peer.closeCode,1008);assert.deepEqual(peer.messages,[]);assert.equal(active.closeCode,undefined);
  }
  const poll=await legacy.handle({path:'/api/lockers/gateway/site-1/poll',method:'POST',authorization:'Bearer migration-fixture',contentType:'application/json',body:Buffer.from('{}')});
  assert.equal(JSON.parse(poll.body.toString()).command.id,cmd(1).id);
  await sdk.issueCommand(p,cmd(2));assert.deepEqual(active.messages,[]);
  await migrated.ready(cmd(1).id);assert.equal(active.closeCode,1008);assert.deepEqual(migrated.messages,[]);
  const result={commandId:cmd(1).id,outcome:'accepted',mechanicalConfirmed:false};
  for(let n=0;n<2;n++){
   const r=await migrated.send('COMMAND_RESULT',result);assert.equal(migrated.take('RESULT_ACK').correlationId,r.id);
   if(n===0)assert.equal(migrated.take('COMMAND_DELIVERY').payload.commandId,cmd(2).id);
  }
  const saved=await s.transaction(p,tx=>tx.getCommand(cmd(1).id));assert.equal(saved?.link,undefined);
  assert.equal(saved?.outcome,'accepted');assert.deepEqual(saved?.reconciledOnLink,{mechanicalConfirmed:false});
 }finally{for(const peer of [active,unknown,queued,migrated])peer.end();}
});

test('unsigned OTA only announces a cataloged matching release over current READY; host diagnostic authorization still applies',async()=>{
 const origin='https://localhost';const board={target:'YN038-V1.1',model:9};const other={...p,hwRev:'different'};
 const catalog=new DeviceOtaCatalog(origin,[{principal:p,...board},{principal:other,...board}]);
 const bytes=Buffer.from('fixture-image');const fields={...board,url:origin+'/fw.bin',release_counter:2,version:'r2'};
 const manifest=catalog.register(p,fields,bytes);
 const s=new MemoryDemoStore(), sdk=new DeviceLinkV2({origin,store:s,ota:catalog,clock:()=>now,resolveAccessKey:staticDeviceAccessKeys([{principal:p,key}])});
 const peer=new Peer(sdk),candidate=new Peer(sdk,2);
 try{
  assert.equal(await sdk.announceOta(p,manifest),false);
  await peer.authenticate();await peer.sync();assert.equal(await sdk.announceOta(p,manifest),false);assert.deepEqual(peer.messages,[]);
  await peer.send('READY');
  assert.equal(await sdk.announceOta(other,manifest),false);
  assert.equal(await sdk.announceOta(p,{...manifest,model:10}),false);
  assert.equal(await sdk.announceOta(p,{...manifest,target:'other-board'}),false);
  assert.equal(await sdk.announceOta(p,createManifest({...fields,url:origin+'/unregistered.bin'},bytes)),false);
  assert.deepEqual(peer.messages,[]);
  await candidate.authenticate();await candidate.sync();
  assert.equal(await sdk.announceOta(p,manifest),true);const ota=peer.take('OTA_AVAILABLE');assert.deepEqual(JSON.parse(JSON.stringify(ota.payload)),{schema:1,available:true,manifest});
  assert.equal(ota.sessionId,peer.session);assert.equal(ota.generation,peer.generation);assert.deepEqual(candidate.messages,[]);
  await peer.send('OTA_STATUS',{phase:'boot_committed',version:'r2',counter:2,error:0},ota.id);
  await sdk.announceConfig(p,3);const cfg=peer.take('CONFIG_UPDATE');assert.deepEqual({...cfg.payload},{revision:3});
  await peer.send('DEVICE_STATUS',{configRevision:2},cfg.id);
  await assert.rejects(sdk.requestDiagnostic(p,{scope:'diagnostics',operation:'restart'},async()=>false),/link_diagnostic_denied/);
  const did=await sdk.requestDiagnostic(p,{scope:'diagnostics',operation:'snapshot'},async()=>true);assert.equal(peer.take('DIAG_REQUEST').id,did);
  const diagnostic={operation:'snapshot',status:'ok',details:{heap:123}};
  await peer.send('DIAG_RESPONSE',diagnostic,did!);
  const audit=await s.transaction(p,tx=>tx.getLinkAudit!('diagnostic',did!));assert.equal(audit?.kind,'diagnostic');assert.equal(audit?.response?.status,'ok');
  const chunk={chunkId:`${boot}-1`,firstSeq:'1',lastSeq:'1',records:[{bootId:boot,seq:'1',uptimeMs:'100',component:'r1_worker',level:'INFO',event:'session_ready'}]};
  for(let n=0;n<2;n++){
   const m=await peer.send('LOG_CHUNK',chunk);const ack=peer.take('LOG_ACK');assert.equal(ack.correlationId,m.id);assert.deepEqual({...ack.payload},{chunkId:chunk.chunkId,lastSeq:'1'});
  }
  const record=await s.transaction(p,tx=>tx.getLinkAudit!('log',chunk.chunkId));assert.equal(record?.kind,'log');
  await peer.send('DIAG_RESPONSE',diagnostic,id());assert.equal(peer.closeCode,1008);
  assert.equal(await sdk.announceOta(p,manifest),false);
  await candidate.send('READY');assert.equal(await sdk.announceOta(p,manifest),true);
  assert.equal(candidate.take('OTA_AVAILABLE').sessionId,candidate.session);assert.deepEqual(peer.messages,[]);
 }finally{peer.end();candidate.end();}
});

test('wire exact bounds, UTF-8, duplicate keys, numeric/schema and transcript',()=>{
 const peer=new Peer(create(new MemoryDemoStore()));
 try{
  const base=peer.message('HELLO');
  const good=encodeDeviceLink(base);assert.equal(good.length<4096,true);
  const padded=Buffer.concat([good,Buffer.alloc(4096-good.length,32)]);assert.equal(decodeDeviceLink(padded).id,base.id);
  for(const invalid of [Buffer.concat([padded,Buffer.from(' ')]),Buffer.from([0xc0,0x80]),Buffer.from('{"v":2,"v":2}'),
    Buffer.from(JSON.stringify({...base,v:1})),Buffer.from(JSON.stringify({...base,generation:2**32})),
    Buffer.from(JSON.stringify({...base,id:'G'.repeat(32)})),Buffer.from(JSON.stringify({...base,payload:{a:'\ud811'}})),
    Buffer.from(JSON.stringify({...base,payload:{a:Array(193).fill(0)}})),Buffer.from(JSON.stringify({...base,payload:{a:[[[[[[[]]]]]]]}}))])assert.throws(()=>decodeDeviceLink(invalid));
  const nonce='b'.repeat(32),session='e'.repeat(32);
  assert.equal(deviceLinkTranscript(p.deviceId,p.siteId,boot,4294967295,session,nonce,nonce).toString('ascii'),
      `adh-wss-v2\ngw-1\nsite-1\n${boot}\n4294967295\n${session}\n${nonce}\n${nonce}\n`);
 }finally{peer.end();}
});
