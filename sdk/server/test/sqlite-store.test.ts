import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, realpathSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { spawn } from 'node:child_process';
import { SqliteDeviceStore, MemoryDemoStore, DeviceLinkV2, type Command, type DeviceEvent, type DeviceTransaction } from '../src/index.js';

const p={deviceId:'gateway',siteId:'site',model:'YN038',hwRev:'rev-a'};
const eventId='a'.repeat(32)+'-0000000000000001';
const event:DeviceEvent={id:eventId,version:1,type:'DEVICE_EVENT',sessionId:'c'.repeat(32),generation:2,sequence:'1',eventType:4,uptimeMs:'200',encoding:'hex',payload:'7b7d'};
const cmd:Command={id:'00000000-0000-0000-0000-000000000001',siteId:p.siteId,mappingVersion:'E100',holdMs:200,row:10,column:4,expiresAt:'2031-01-01T00:00:10.001Z'};
const other:Command={...cmd,id:'00000000-0000-0000-0000-000000000002'};
const nonce='b'.repeat(32), request='a'.repeat(32), sid='c'.repeat(32);
const uptime=Date.parse(cmd.expiresAt);
const temp=()=>mkdtempSync(join(realpathSync(tmpdir()),'adh-sdk-sqlite-'));

test('SQLite reopens replay, ready, command/result, event and outbox without mixing principals',async()=>{
 const directory=temp();let store:SqliteDeviceStore|undefined;
 try{
  store=await SqliteDeviceStore.open(directory);
  const link=new DeviceLinkV2({store,origin:'https://local.test',resolveAccessKey:async()=>null,clock:()=>uptime-1000});
  await link.issueCommand(p,cmd); // existing explicit DeviceStore override seam
  await store.transaction(p,async tx=>{
   await tx.addNonce(nonce);await tx.addRequest(request);
   await tx.putSession({id:sid,bootId:'d'.repeat(32),generation:2,nonce,expiresAt:uptime,ready:true,link:{activation:3}});
   await tx.putCommand({command:cmd,state:'issued',link:{stage:'accepted'}});
   await tx.insertEvent(event);
   await tx.putCommand({command:cmd,state:'terminal',outcome:'unknown',link:{stage:'accepted',mechanicalConfirmed:false}});
   await tx.putLinkAudit!({kind:'log',id:'audit-1',content:{kept:true}});
  });
  await store.close();await assert.rejects(store.transaction(p,async()=>null),/closed_or_failed/);
  store=await SqliteDeviceStore.open(directory);const reopened=store;
  await reopened.transaction(p,async tx=>{
   assert.equal(await tx.hasNonce(nonce),true);assert.equal(await tx.hasRequest(request),true);
   assert.equal((await tx.getSession(sid))?.link?.activation,3);assert.deepEqual(await tx.getEvent(eventId),event);
   assert.equal((await tx.getCommand(cmd.id))?.outcome,'unknown');assert.equal(await tx.getExpiryWatermark(),uptime);
   assert.equal((await tx.getLinkAudit!('log','audit-1'))?.kind,'log');
  });
  const outbox=await reopened.readOutbox(p);assert.deepEqual(outbox.map(x=>x.kind),['event','result']);
  assert.deepEqual(await reopened.readOutbox({...p,deviceId:'other-gateway'}),[]);
  await reopened.acknowledgeOutbox(p,'event',eventId);await reopened.acknowledgeOutbox(p,'event',eventId);
  assert.deepEqual(await reopened.transaction(p,tx=>tx.getEvent(eventId)),event); // journal retained forever
  assert.deepEqual((await reopened.readOutbox(p,1)).map(x=>x.kind),['result']);
  // Injecting an external adapter remains supported; it must not open SQLite itself.
  const ram=new MemoryDemoStore();const external=new DeviceLinkV2({store:ram,origin:'https://local.test',resolveAccessKey:async()=>null,clock:()=>uptime-1000});
  await external.issueCommand(p,cmd);assert.equal((await ram.transaction(p,tx=>tx.getCommand(cmd.id)))?.state,'queued');
  assert.equal((await reopened.transaction(p,tx=>tx.getCommand(cmd.id)))?.state,'terminal');
 }finally{await store?.close();rmSync(directory,{recursive:true,force:true});}
});

test('SQLite serializes independent handles and rolls back conflicts, swallowed failures and escaped tx',async()=>{
 const directory=temp();let a:SqliteDeviceStore|undefined,b:SqliteDeviceStore|undefined;
 try{
  await assert.rejects(SqliteDeviceStore.open('relative-dir'),/absolute_directory_required/);
  a=await SqliteDeviceStore.open(directory);b=await SqliteDeviceStore.open(directory);
  await a.transaction(p,async tx=>{await tx.putCommand({command:cmd,state:'issued',link:{}});});
  await assert.rejects(b.transaction(p,async tx=>{await tx.addRequest(request);await tx.putCommand({command:other,state:'issued',link:{}});}),/UNIQUE/);
  const otherEvent={...event,id:'other'};
  await a.transaction(p,tx=>tx.insertEvent(event));
  await assert.rejects(b.transaction(p,async tx=>{
   try{await tx.insertEvent(event);}catch{/* must not allow a partial commit */}
   await tx.insertEvent(otherEvent);
  }),/tainted/);
  const results=await Promise.allSettled([a.transaction(p,tx=>tx.addNonce(nonce)),b.transaction(p,tx=>tx.addNonce(nonce))]);
  assert.equal(results.filter(r=>r.status==='fulfilled').length,1);
  await a.transaction(p,async tx=>{
   assert.equal(await tx.hasRequest(request),false);assert.equal(await tx.getEvent(otherEvent.id),undefined);
   assert.equal(await tx.getCommand(other.id),undefined);assert.equal(await tx.hasNonce(nonce),true);
  });
  let escaped:DeviceTransaction|undefined;await b.transaction(p,async tx=>{escaped=tx;});await assert.rejects(escaped!.addRequest(request),/transaction_ended/);
  assert.equal((await b.readOutbox(p)).length,1);
  await assert.rejects(b.transaction(p,tx=>tx.putCommand({command:{...cmd,row:1},state:'issued',link:{}})),/command_conflict/);
 }finally{await a?.close();await b?.close();rmSync(directory,{recursive:true,force:true});}
});

test('SQLite recovers after a subprocess is killed inside a real transaction', {timeout:15000},async()=>{
 const directory=temp();let store:SqliteDeviceStore|undefined;
 try{
  store=await SqliteDeviceStore.open(directory);await store.transaction(p,async tx=>{await tx.addNonce(nonce);});await store.close();
  const moduleUrl=new URL('../src/index.js',import.meta.url).href;
  const script=`import {SqliteDeviceStore} from ${JSON.stringify(moduleUrl)};
   import {writeSync} from 'node:fs';
   const [directory,p,e]=[process.argv[1],${JSON.stringify(p)},${JSON.stringify(event)}];
   const store=await SqliteDeviceStore.open(directory);
   await store.transaction(p,async tx=>{
     await tx.addRequest(${JSON.stringify(request)});
     for(let i=0;i<300;i++)await tx.insertEvent({...e,id:'interrupted-'+i,payload:'a'.repeat(5000)});
     writeSync(1,'inside-transaction');await new Promise(resolve=>setTimeout(resolve,60000));
   });`;
  const killed=await new Promise<{status:number|null;signal:NodeJS.Signals|null;armed:boolean;errorText:string}>((resolve,reject)=>{
   const child=spawn(process.execPath,['--input-type=module','-e',script,directory],{stdio:['ignore','pipe','pipe'],env:{...process.env,NODE_TEST_CONTEXT:''}});
   let stdout='',errorText='',armed=false;
   const timer=setTimeout(()=>child.kill('SIGKILL'),9000);
   child.stdout.on('data',chunk=>{
    stdout+=String(chunk);
    if(!armed&&stdout.includes('inside-transaction')){armed=true;child.kill('SIGKILL');}
   });
   child.stderr.on('data',chunk=>errorText+=String(chunk));
   child.once('error',error=>{clearTimeout(timer);reject(error);});
   child.once('close',(status,signal)=>{clearTimeout(timer);resolve({status,signal,armed,errorText});});
  });
  assert.ok(killed.armed,killed.errorText);assert.equal(killed.signal,'SIGKILL');assert.notEqual(killed.status,0);
  store=await SqliteDeviceStore.open(directory);
  await store.transaction(p,async tx=>{
   assert.equal(await tx.hasNonce(nonce),true);assert.equal(await tx.hasRequest(request),false);assert.equal(await tx.getEvent('interrupted-299'),undefined);
  });assert.deepEqual(await store.readOutbox(p),[]);
 }finally{await store?.close();rmSync(directory,{recursive:true,force:true});}
});

test('SQLite rejects an existing foreign DB without modifying its bytes',async()=>{
 const directory=temp();
 try{
  const file=join(directory,'device-ledger.sqlite');writeFileSync(file,Buffer.alloc(0),{flag:'wx',mode:0o600});
  const {DatabaseSync}=await import('node:sqlite');const foreign=new DatabaseSync(file);
  try{foreign.exec('CREATE TABLE foreign_data(x); INSERT INTO foreign_data VALUES(42);');}finally{foreign.close();}
  const bytes=readFileSync(file);await assert.rejects(SqliteDeviceStore.open(directory),/sqlite_store_schema/);
  assert.deepEqual(readFileSync(file),bytes);
 }finally{rmSync(directory,{recursive:true,force:true});}
});

test('SQLite capacity fails closed without dropping an event or its local outbox independently',async()=>{
 const directory=temp();let store:SqliteDeviceStore|undefined;
 try{
  store=await SqliteDeviceStore.open(directory,{maxRecordsPerPrincipal:1,maxBytes:1024**2});
  await assert.rejects(store.transaction(p,tx=>tx.insertEvent(event)),/sqlite_store_capacity/);
  assert.equal(await store.transaction(p,tx=>tx.getEvent(eventId)),undefined);
  assert.deepEqual(await store.readOutbox(p),[]);
  await store.transaction(p,tx=>tx.addNonce(nonce));
  await assert.rejects(store.transaction(p,tx=>tx.addRequest(request)),/sqlite_store_capacity/);
  assert.equal(await store.transaction(p,tx=>tx.hasNonce(nonce)),true);
 }finally{await store?.close();rmSync(directory,{recursive:true,force:true});}
});
