import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createServer, request } from 'node:https';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { execFileSync } from 'node:child_process';
import { createHash, generateKeyPairSync } from 'node:crypto';
import { DeviceServer, MemoryDemoStore, nodeHandler, staticBearerAuth, createSignedManifest } from '../src/index.js';
import { principal, hello, report, event, transports } from './fixtures.js';
test('HTTPS fixture: four transports and failed higher-generation candidate preserve old session/events/ERP/OTA, verified TLS same Bearer no redirects',async()=>{
 const dir=mkdtempSync(join(tmpdir(),'adh-sdk-tls-'));const key=join(dir,'key.pem'),cert=join(dir,'cert.pem');
 try{
  execFileSync(process.env.OPENSSL??'openssl',['req','-x509','-newkey','rsa:2048','-nodes','-keyout',key,'-out',cert,'-days','1','-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost'],{stdio:'ignore'});
  const token='ephemeral-https-test-credential';const image=Buffer.from('temporary-image-fixture');const signing=generateKeyPairSync('rsa',{modulusLength:2048});let origin='';
  const store=new MemoryDemoStore();
   const sdk=new DeviceServer({origin:'https://localhost',store,authenticate:staticBearerAuth([{token,principal}]),ota:{manifest:async()=>createSignedManifest({release_counter:2,model:0,target:'esp32s3',version:'2.0.0',url:origin+'/firmware/image.bin'},image,signing.privateKey),image:async(_p,path)=>path==='/firmware/image.bin'?{bytes:image,manifest:createSignedManifest({release_counter:2,model:0,target:'esp32s3',version:'2.0.0',url:origin+'/firmware/image.bin'},image,signing.privateKey)}:null}});
  const server=createServer({key:readFileSync(key),cert:readFileSync(cert)},nodeHandler(sdk));
  await new Promise<void>(r=>server.listen(0,'127.0.0.1',r));const address=server.address();assert.ok(address&&typeof address!=='string');origin='https://localhost';
  // The wire origin is DNS HTTPS without a port, as provisioned by firmware.
  // Only this in-process fixture's TCP connection uses an ephemeral local port.
  type Reply={status:number;body:Buffer;headers:Record<string,unknown>};
  const send=(path:string,body?:unknown,credential=token,trust=true)=>new Promise<Reply>((resolve,reject)=>{const raw=body===undefined?Buffer.alloc(0):Buffer.from(JSON.stringify(body));const req=request({host:'127.0.0.1',servername:'localhost',port:address.port,path,method:body===undefined?'GET':'POST',...(trust?{ca:readFileSync(cert)}:{}),headers:{authorization:'Bearer '+credential,'content-type':'application/json','content-length':String(raw.length)}},res=>{const chunks:Buffer[]=[];res.on('data',(b:Buffer)=>chunks.push(b));res.on('end',()=>resolve({status:res.statusCode!,body:Buffer.concat(chunks),headers:res.headers}));});req.on('error',reject);req.end(raw);});
  try{
   await assert.rejects(send('/firmware/image.bin',undefined,token,false));
   assert.equal((await send('/firmware/image.bin',undefined,'wrong')).status,401);
   const h=await send('/api/device/v1/session/bootstrap',hello);assert.equal(h.status,200);const sid=(JSON.parse(h.body.toString()) as {sessionId:string}).sessionId;
   // Exercise the actual raw HTTPS/SDK boundary and persisted report, not a
   // reimplemented validator. A rejected transport must not consume requestId.
   for(const [index,transport] of transports.entries()){
    const body=report(sid,transport);body.requestId=(index+8).toString(16).repeat(32);
    const unknown={...body,status:{...body.status,transport:'unknown'}};
    const rejected=await send('/api/device/v1/session/ready',unknown);
    assert.equal(rejected.status,400);assert.deepEqual(JSON.parse(rejected.body.toString()),{error:'invalid_request'});
    const ready=await send('/api/device/v1/session/ready',body);assert.equal(ready.status,200);
    assert.deepEqual(JSON.parse(ready.body.toString()),{version:1,type:'SERVER_REPORT_ACK',deviceId:body.deviceId,bootId:body.bootId,generation:body.generation,sessionNonce:body.sessionNonce,requestId:body.requestId,sessionId:sid,leaseMs:60000});
    await store.transaction(principal,async tx=>{const saved=await tx.getSession(sid);assert.equal(saved?.status?.transport,transport);assert.equal(saved?.status?.rssiDbm,transport==='wifi'?-65:null);});
   }
   // A prospective generation must coexist with the lower-route Ready session.
   const active={...report(sid,'cellular'),requestId:'c'.repeat(32)};
   assert.equal((await send('/api/device/v1/session/ready',active)).status,200);
   const oldSession=await store.transaction(principal,tx=>tx.getSession(sid));
   assert.equal(oldSession?.ready,true);assert.equal(oldSession?.generation,7);
   const candidateHello={...hello,generation:8,sessionNonce:'d'.repeat(32),requestId:'e'.repeat(32)};
   const candidateAck=await send('/api/device/v1/session/bootstrap',candidateHello);assert.equal(candidateAck.status,200);
   const candidateSid=(JSON.parse(candidateAck.body.toString()) as {sessionId:string}).sessionId;assert.notEqual(candidateSid,sid);
   const rejectedCandidate=await send('/api/device/v1/session/ready',{...report(candidateSid,'ethernet'),generation:8,sessionNonce:'0'.repeat(32),requestId:'f'.repeat(32)});
   assert.equal(rejectedCandidate.status,409);assert.deepEqual(JSON.parse(rejectedCandidate.body.toString()),{error:'invalid_session'});
   await store.transaction(principal,async tx=>{assert.equal((await tx.listSessions()).length,2);assert.deepEqual(await tx.getSession(sid),oldSession);assert.equal((await tx.getSession(candidateSid))?.ready,false);});
   assert.equal((await send('/api/device/v1/events',{...event(candidateSid),generation:8})).status,409);
   assert.equal((await send('/api/device/v1/firmware/manifest',{schema:1,session_id:candidateSid,target:'esp32s3',release_counter:1,version:'1.0.0'})).status,409);
   // All following events/ERP/manifest operations still use the old live session.
   assert.equal((await send('/api/device/v1/events',event(sid))).status,200);
   const command={id:'00000000-0000-0000-0000-000000000007',siteId:principal.siteId,mappingVersion:'E100' as const,holdMs:200 as const,row:1,column:1,expiresAt:new Date(Date.now()+12000).toISOString()};await sdk.issueCommand(principal,command);
   const poll=await send('/api/lockers/gateway/site-1/poll',{});assert.equal(poll.status,200);assert.deepEqual(JSON.parse(poll.body.toString()).command,command);
   const receipt=await send('/api/lockers/gateway/site-1/commands/'+command.id+'/result',{outcome:'unknown'});assert.equal(receipt.status,200);assert.equal(JSON.parse(receipt.body.toString()).operation.status,'needs_review');assert.equal(JSON.parse((await send('/api/lockers/gateway/site-1/poll',{})).body.toString()).command,null);
   const m=await send('/api/device/v1/firmware/manifest',{schema:1,session_id:sid,target:'esp32s3',release_counter:1,version:'1.0.0'});assert.equal(m.status,200);const manifest=JSON.parse(m.body.toString()).manifest;assert.equal(manifest.url,origin+'/firmware/image.bin');
   const got=await send('/firmware/image.bin');assert.equal(got.status,200);assert.equal(got.headers.location,undefined);assert.equal(Number(got.headers['content-length']),manifest.image_size);assert.equal(createHash('sha256').update(got.body).digest('hex'),manifest.sha256);assert.deepEqual(got.body,image);
   assert.deepEqual(await store.transaction(principal,tx=>tx.getSession(sid)),oldSession);
  } finally {await new Promise<void>((resolve,reject)=>server.close(e=>e?reject(e):resolve()));}
 } finally {rmSync(dir,{recursive:true,force:true});}
});
