import { test } from 'node:test';
import assert from 'node:assert/strict';
import { DeviceServer, MemoryDemoStore, decodeJson, staticBearerAuth, type DeviceStore, type DeviceTransaction, type Principal, type Command } from '../src/index.js';
import { principal, hello, report, event } from './fixtures.js';
const token='unit-test-ephemeral-credential';
function setup(store:DeviceStore=new MemoryDemoStore(),protocol?:0|1){const p={...principal,...(protocol===undefined?{}:{protocol})};return new DeviceServer({origin:'https://device.example',store,authenticate:staticBearerAuth([{token,principal:p}])});}
async function post(sdk:DeviceServer,path:string,body:unknown,authorization='Bearer '+token){const r=await sdk.handle({method:'POST',path,body:Buffer.from(JSON.stringify(body)),authorization,contentType:'application/json'});return {status:r.status,body:JSON.parse(Buffer.from(r.body).toString()) as Record<string,any>};}
async function ready(sdk:DeviceServer){const h=await post(sdk,'/api/device/v1/session/bootstrap',hello);assert.equal(h.status,200);const sid=h.body.sessionId as string;assert.equal((await post(sdk,'/api/device/v1/session/ready',report(sid))).status,200);return sid;}
const poll='/api/lockers/gateway/site-1/poll';
test('bounded decoder rejects duplicate decoded keys, malformed UTF8, NUL, depth, trailing and numeric overflow',()=>{for(const raw of ['{"a":1,"a":2}','{"a":1,"\\u0061":2}','{"a":"\\u0000"}','{"a":1}x','{"a":1e999}','{"a":'+ '['.repeat(10)+'0'+']'.repeat(10)+'}'])assert.throws(()=>decodeJson(Buffer.from(raw)));assert.throws(()=>decodeJson(Buffer.from([0xff])));});
test('exact session ACK echoes, principal binding, nonce and request replay, lease expiry',async()=>{
 let now=100000;const sdk=new DeviceServer({origin:'https://device.example',store:new MemoryDemoStore(),authenticate:staticBearerAuth([{token,principal}]),clock:()=>now});
 assert.equal((await post(sdk,poll,{})).status,409);assert.equal((await post(sdk,'/api/device/v1/session/bootstrap',{...hello,model:'fake'})).status,403);
 assert.equal((await post(sdk,'/api/device/v1/session/bootstrap',hello,'Bearer wrong')).status,401);
 const h=await post(sdk,'/api/device/v1/session/bootstrap',hello);assert.deepEqual(h.body,{version:1,type:'SERVER_HELLO_ACK',deviceId:hello.deviceId,bootId:hello.bootId,generation:7,sessionNonce:hello.sessionNonce,requestId:hello.requestId,sessionId:h.body.sessionId});
 assert.equal((await post(sdk,poll,{})).status,409);
 assert.equal((await post(sdk,'/api/device/v1/session/bootstrap',hello)).status,409);
 assert.equal((await post(sdk,'/api/device/v1/session/bootstrap',{...hello,requestId:'6'.repeat(32)})).status,409);
 const r=report(h.body.sessionId);assert.equal((await post(sdk,'/api/device/v1/session/ready',{...r,sessionNonce:'0'.repeat(32)})).status,409);
 const a=await post(sdk,'/api/device/v1/session/ready',r);assert.equal(a.body.leaseMs,60000);assert.equal(a.body.requestId,r.requestId);assert.equal(a.body.sessionNonce,r.sessionNonce);
 assert.equal((await post(sdk,'/api/device/v1/session/ready',r)).status,409);assert.equal((await post(sdk,poll,{})).status,200);now+=60000;assert.equal((await post(sdk,poll,{})).status,409);
});
test('strict telemetry checks full snapshot and frozen ADH; uint64 events and immutable payload',async()=>{
 const sdk=setup();const h=await post(sdk,'/api/device/v1/session/bootstrap',hello);const r=report(h.body.sessionId);
 assert.equal((await post(sdk,'/api/device/v1/session/ready',{...r,status:{...r.status,freeHeapBytes:-1}})).status,400);
 assert.equal((await post(sdk,'/api/device/v1/session/ready',{...r,adh:{...r.adh,busy:true}})).status,400);
 assert.equal((await post(sdk,'/api/device/v1/session/ready',r)).status,200);const e=event(h.body.sessionId);
 assert.equal((await post(sdk,'/api/device/v1/events',{...e,sequence:'18446744073709551616'})).status,400);
 const results=await Promise.all(Array.from({length:12},()=>post(sdk,'/api/device/v1/events',e)));assert.ok(results.every(r=>r.status===200));
 assert.equal((await post(sdk,'/api/device/v1/events',{...e,payload:'00'})).status,409);
});
class ControlledStore implements DeviceStore {
 readonly inner=new MemoryDemoStore(); defer=false; fail=false; entered:()=>void=()=>{}; release:()=>void=()=>{};
 async transaction<T>(p:Principal,work:(tx:DeviceTransaction)=>Promise<T>):Promise<T>{return this.inner.transaction(p,async tx=>{const result=await work(tx);if(this.defer){this.entered();await new Promise<void>(r=>{this.release=r;});}if(this.fail)throw new Error('injected durable commit failure');return result;});}
}
test('event ACK waits for deferred durable commit; failure rolls back and is observable',async()=>{
 const store=new ControlledStore();const sdk=setup(store);const sid=await ready(sdk);const e=event(sid);let finished=false;
 const entered=new Promise<void>(r=>{store.entered=r;});store.defer=true;const pending=post(sdk,'/api/device/v1/events',e).then(r=>{finished=true;return r;});await entered;
 await new Promise<void>(r=>setImmediate(r));assert.equal(finished,false);store.release();assert.equal((await pending).status,200);
 store.defer=false;store.fail=true;const e2={...e,id:'5'.repeat(32)+'-0000000000000002',sequence:'2'};assert.equal((await post(sdk,'/api/device/v1/events',e2)).status,500);store.fail=false;
 assert.equal(await store.inner.transaction(principal,tx=>tx.getEvent(e2.id)),undefined);assert.equal((await post(sdk,'/api/device/v1/events',e2)).status,200);
});
test('commands immutable, ordered watermark, one-shot issuance, unknown manual review and durable receipts',async()=>{
 const sdk=setup();await ready(sdk);const c:Command={id:'00000000-0000-0000-0000-000000000001',siteId:principal.siteId,mappingVersion:'E100',holdMs:200,row:10,column:4,expiresAt:new Date(Date.now()+12000).toISOString()};
 await sdk.issueCommand(principal,c);await sdk.issueCommand(principal,c);await assert.rejects(sdk.issueCommand(principal,{...c,row:1}));
 await assert.rejects(sdk.issueCommand(principal,{...c,id:'00000000-0000-0000-0000-000000000002'}));
 await assert.rejects(sdk.issueCommand(principal,{...c,column:5}));const polls=await Promise.all([post(sdk,poll,{}),post(sdk,poll,{})]);assert.equal(polls.filter(p=>p.body.command!==null).length,1);
 assert.equal((await post(sdk,poll,{})).body.command,null);const path='/api/lockers/gateway/site-1/commands/'+c.id+'/result';
 assert.equal((await post(sdk,path,{outcome:'unknown'})).body.operation.status,'needs_review');assert.equal((await post(sdk,path,{outcome:'unknown'})).status,200);assert.equal((await post(sdk,path,{outcome:'accepted'})).status,409);
 await sdk.issueCommand(principal,c);assert.equal((await post(sdk,poll,{})).body.command,null);await assert.rejects(sdk.issueCommand(principal,{...c,expiresAt:new Date(Date.now()+240000).toISOString()}));
 assert.equal((await post(sdk,'/api/lockers/gateway/another/poll',{})).status,404);
});
test('durable failures roll back session replay reservations, command claims and receipts',async()=>{
 const store=new ControlledStore();const sdk=setup(store);store.fail=true;assert.equal((await post(sdk,'/api/device/v1/session/bootstrap',hello)).status,500);store.fail=false;const h=await post(sdk,'/api/device/v1/session/bootstrap',hello);const r=report(h.body.sessionId as string);store.fail=true;assert.equal((await post(sdk,'/api/device/v1/session/ready',r)).status,500);store.fail=false;assert.equal((await post(sdk,'/api/device/v1/session/ready',r)).status,200);
 const c:Command={id:'00000000-0000-0000-0000-000000000003',siteId:principal.siteId,mappingVersion:'E100',holdMs:200,row:1,column:1,expiresAt:new Date(Date.now()+12000).toISOString()};
 store.fail=true;await assert.rejects(sdk.issueCommand(principal,c));store.fail=false;await sdk.issueCommand(principal,c);
 store.fail=true;assert.equal((await post(sdk,poll,{})).status,500);store.fail=false;assert.equal((await post(sdk,poll,{})).body.command.id,c.id);
 const path='/api/lockers/gateway/site-1/commands/'+c.id+'/result';store.fail=true;assert.equal((await post(sdk,path,{outcome:'unknown'})).status,500);store.fail=false;
 assert.equal((await store.inner.transaction(principal,tx=>tx.getCommand(c.id)))?.state,'issued');assert.equal((await post(sdk,path,{outcome:'unknown'})).status,200);
});
test('concurrent conflicting event insertions and command issuance have one winner',async()=>{
 const sdk=setup();const sid=await ready(sdk);const e=event(sid);const results=await Promise.all([post(sdk,'/api/device/v1/events',e),post(sdk,'/api/device/v1/events',{...e,payload:'00'})]);assert.deepEqual(results.map(x=>x.status).sort(),[200,409]);
 const c:Command={id:'00000000-0000-0000-0000-000000000004',siteId:principal.siteId,mappingVersion:'E100',holdMs:200,row:1,column:1,expiresAt:new Date(Date.now()+16000).toISOString()};const issued=await Promise.allSettled([sdk.issueCommand(principal,c),sdk.issueCommand(principal,{...c,id:'00000000-0000-0000-0000-000000000005'})]);assert.equal(issued.filter(x=>x.status==='fulfilled').length,1);
});
test('firmware 17-second command TTL inclusive boundary and immutable expiry',async()=>{
 let now=Date.UTC(2026,11,3);const sdk=new DeviceServer({origin:'https://device.example',store:new MemoryDemoStore(),authenticate:staticBearerAuth([{token,principal}]),clock:()=>now});await ready(sdk);
 const c:Command={id:'00000000-0000-0000-0000-000000000006',siteId:principal.siteId,mappingVersion:'E100',holdMs:200,row:1,column:1,expiresAt:new Date(now+17000).toISOString()};
 await assert.rejects(sdk.issueCommand(principal,{...c,expiresAt:new Date(now+17001).toISOString()}));await sdk.issueCommand(principal,c);assert.equal((await post(sdk,poll,{})).body.command.expiresAt,c.expiresAt);
});
test('same durable event survives new session envelope, changed content conflicts',async()=>{
 const sdk=setup();const sid=await ready(sdk);const e=event(sid);assert.equal((await post(sdk,'/api/device/v1/events',e)).status,200);
 const h=await post(sdk,'/api/device/v1/session/bootstrap',{...hello,sessionNonce:'a'.repeat(32),requestId:'b'.repeat(32),generation:8});const sid2=h.body.sessionId as string;
 assert.equal((await post(sdk,'/api/device/v1/session/ready',{...report(sid2),sessionNonce:'a'.repeat(32),requestId:'c'.repeat(32),generation:8})).status,200);
 assert.equal((await post(sdk,'/api/device/v1/events',{...e,sessionId:sid2,generation:8})).status,200);assert.equal((await post(sdk,'/api/device/v1/events',{...e,sessionId:sid2,generation:8,payload:'00'})).status,409);
});
test('image GET rejects a provider length/hash mismatch, off-origin URL and cannot redirect',async()=>{
 const {generateKeyPairSync}=await import('node:crypto');const {createSignedManifest}=await import('../src/index.js');const {privateKey}=generateKeyPairSync('rsa',{modulusLength:2048});const bytes=Buffer.from('image');let url='https://device.example/image.bin';let corrupt=true;
 const sdk=new DeviceServer({origin:'https://device.example',store:new MemoryDemoStore(),authenticate:staticBearerAuth([{token,principal}]),ota:{manifest:async()=>null,image:async()=>({bytes:corrupt?Buffer.from('corrupt'):bytes,manifest:createSignedManifest({release_counter:2,model:0,target:'esp32s3',version:'2',url},bytes,privateKey)})}});
 const get=()=>sdk.handle({method:'GET',path:'/image.bin',authorization:'Bearer '+token,body:Buffer.alloc(0)});assert.equal((await get()).status,500);corrupt=false;url='https://other.example/image.bin';assert.equal((await get()).status,500);url='https://device.example/image.bin';const r=await get();assert.equal(r.status,200);assert.equal(r.headers.location,undefined);assert.deepEqual(r.body,bytes);
});
test('explicit legacy only, no v1 downgrade; OTA snake_case contract',async()=>{
 const legacy=setup(undefined,0);assert.equal((await post(legacy,poll,{})).status,200);assert.equal((await post(legacy,'/api/device/v1/session/bootstrap',hello)).status,403);
 const sdk=setup();const sid=await ready(sdk);assert.equal((await post(sdk,'/api/device/v1/firmware/manifest',{schema:1,session_id:sid,target:'esp32s3',release_counter:1,version:'1.0.0'})).body.available,false);
 assert.equal((await post(sdk,'/api/device/v1/firmware/manifest',{schema:1,sessionId:sid,target:'esp32s3',releaseCounter:1,version:'1.0.0'})).status,400);
});
