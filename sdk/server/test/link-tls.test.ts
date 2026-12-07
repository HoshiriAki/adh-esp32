import test from 'node:test';
import assert from 'node:assert/strict';
import { createServer as httpsServer, request as httpsRequest } from 'node:https';
import { createServer as httpServer, type Server } from 'node:http';
import { connect as tlsConnect, type TLSSocket } from 'node:tls';
import { connect as tcpConnect } from 'node:net';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { execFileSync } from 'node:child_process';
import { createHash, createHmac, randomBytes } from 'node:crypto';
import { DeviceImageServer, DeviceOtaCatalog, DeviceLinkV2, DEVICE_LINK_PATH, MemoryDemoStore,
  staticBearerAuth, staticDeviceAccessKeys, nodeDeviceLinkV2Upgrade, nodeHandler, decodeDeviceLink, type DeviceLinkEnvelope } from '../src/index.js';

const id=()=>randomBytes(16).toString('hex');
const access=Buffer.from('local fixture only');
const principal={deviceId:'gateway-1',siteId:'site-1',model:'YN038',hwRev:'rev-a'};
const clientFrame=(body:Buffer,opcode=1,final=true)=>{
 const mask=randomBytes(4);const use16=body.length>125;
 const header=Buffer.alloc(use16?4:2);header[0]=opcode|(final?0x80:0);header[1]=0x80|(use16?126:body.length);
 if(use16)header.writeUInt16BE(body.length,2);
 return Buffer.concat([header,mask,Buffer.from(body.map((v,i)=>v^mask[i%4]!))]);
};
const port=async (server:Server)=>{
 await new Promise<void>(resolve=>server.listen(0,'127.0.0.1',resolve));const a=server.address();assert.ok(a&&typeof a==='object');return a.port;
};
const stop=(server:Server)=>new Promise<void>(r=>server.close(()=>r()));

class Client {
 data=Buffer.alloc(0);waiter?:()=>void;done=false;
 constructor(readonly socket:TLSSocket){
  socket.on('data',( chunk:Buffer)=>{this.data=Buffer.concat([this.data,chunk]);this.waiter?.();});
  socket.on('close',()=>{this.done=true;this.waiter?.();});socket.on('error',()=>{this.done=true;this.waiter?.();});
 }
 async wait(ready:()=>boolean){
  while(!ready()){
   assert.ok(!this.done,'socket closed before expected bytes');
   await new Promise<void>((resolve,reject)=>{const timer=setTimeout(()=>reject(new Error('fixture read timeout')),2000);this.waiter=()=>{clearTimeout(timer);delete this.waiter;resolve();};});
  }
 }
 shift(n:number){const b=this.data.subarray(0,n);this.data=this.data.subarray(n);return b;}
 async http(path=DEVICE_LINK_PATH,protocol='adh.v2',version='13'){
  const key=randomBytes(16).toString('base64');
  this.socket.write(`GET ${path} HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: ${version}\r\nSec-WebSocket-Protocol: ${protocol}\r\n\r\n`);
  await this.wait(()=>this.data.indexOf('\r\n\r\n')>=0);
  const reply=this.shift(this.data.indexOf('\r\n\r\n')+4).toString('ascii');
  if(reply.startsWith('HTTP/1.1 101')){
   const accept=createHash('sha1').update(key+'258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
   assert.ok(reply.includes(`Sec-WebSocket-Accept: ${accept}\r\n`));assert.ok(reply.includes('Sec-WebSocket-Protocol: adh.v2\r\n'));
  }
  return Number(reply.split(' ')[1]);
 }
 async frame(){
  await this.wait(()=>this.data.length>=2);const opcode=this.data[0]!&15;const short=this.data[1]!;
  assert.ok(short<=126);const lengthBytes=short===126?4:2;await this.wait(()=>this.data.length>=lengthBytes);
  const length=short===126?this.data.readUInt16BE(2):short;await this.wait(()=>this.data.length>=lengthBytes+length);
  this.shift(lengthBytes);return {opcode,body:this.shift(length)};
 }
 async message(){const f=await this.frame();assert.equal(f.opcode,1);return decodeDeviceLink(f.body);}
 async closed(code:number){const f=await this.frame();assert.equal(f.opcode,8);assert.equal(f.body.readUInt16BE(0),code);}
}

test('real TLS + raw RFC6455 client: subprotocol only, fragmented handshake, mask/size/UTF8/backpressure bounds', {timeout:20000},async()=>{
 const temp=mkdtempSync(join(tmpdir(),'adh-r1-wss-'));const key=join(temp,'key.pem'),cert=join(temp,'cert.pem');
 const sockets:TLSSocket[]=[];let secure:Server|undefined;let plaintext:Server|undefined;
 try{
  execFileSync(process.env.OPENSSL??'openssl',['req','-x509','-newkey','rsa:2048','-nodes','-keyout',key,'-out',cert,'-days','1','-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost'],{stdio:'ignore'});
  const ca=readFileSync(cert);const issuer=new MemoryDemoStore();const origin='https://localhost';
  const wrongBoard={...principal,hwRev:'unprovisioned'};const board={target:'YN038-V1.1',model:9};
  const ota=new DeviceOtaCatalog(origin,[{principal,...board}]);const image=Buffer.from('temporary-unsigned-r1-fixture');
  const path='/artifacts/r1/fixture.bin';const manifest=ota.register(principal,{...board,release_counter:1,version:'fixture.1',url:origin+path},image);
  const sdk=new DeviceLinkV2({store:issuer,origin,ota,resolveAccessKey:staticDeviceAccessKeys([{principal,key:access}])});
  const upgrade=nodeDeviceLinkV2Upgrade(sdk);
  const authenticate=staticBearerAuth([{token:'ready-device-bearer',principal},{token:'other-device-bearer',principal:wrongBoard}]);
  secure=httpsServer({key:readFileSync(key),cert:ca},nodeHandler(new DeviceImageServer({origin,ota,authenticate})));secure.on('upgrade',upgrade);
  const securePort=await port(secure);
  const get=(route:string,token='ready-device-bearer',method='GET')=>new Promise<{status:number;body:Buffer;length:string|undefined;location:string|undefined}>((resolve,reject)=>{
   const req=httpsRequest({host:'127.0.0.1',servername:'localhost',port:securePort,path:route,method,ca,
    headers:{authorization:'Bearer '+token,...(method==='POST'?{'content-length':'2'}:{})}},res=>{
    const bytes:Buffer[]=[];res.on('data',(part:Buffer)=>bytes.push(part));
    res.on('end',()=>resolve({status:res.statusCode!,body:Buffer.concat(bytes),length:res.headers['content-length'],location:res.headers.location}));
   });req.on('error',reject);req.end(method==='POST'?'{}':undefined);
  });
  const connect=(trusted=true,servername='localhost')=>new Promise<Client>((resolve,reject)=>{
   const socket=tlsConnect({host:'127.0.0.1',port:securePort,servername,...(trusted?{ca}:{})});sockets.push(socket);
   socket.once('secureConnect',()=>resolve(new Client(socket)));socket.once('error',reject);
  });
  await assert.rejects(connect(false));await assert.rejects(connect(true,'wrong.local'),{code:'ERR_TLS_CERT_ALTNAME_INVALID'});
  const badRoute=await connect();assert.equal(await badRoute.http('/api/device/v1/session/bootstrap'),404);
  const badProtocol=await connect();assert.equal(await badProtocol.http(DEVICE_LINK_PATH,'adh.v1, adh.v2'),400);
  const badVersion=await connect();assert.equal(await badVersion.http(DEVICE_LINK_PATH,'adh.v2','12'),426);
  plaintext=httpServer();plaintext.on('upgrade',upgrade);const plainPort=await port(plaintext);
  const plainReply=await new Promise<string>((resolve,reject)=>{
   const s=tcpConnect(plainPort,'127.0.0.1',()=>s.write(`GET ${DEVICE_LINK_PATH} HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${randomBytes(16).toString('base64')}\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: adh.v2\r\nX-Forwarded-Proto: https\r\n\r\n`));
   let out='';s.on('data',b=>out+=b);s.on('end',()=>resolve(out));s.on('error',reject);
  });assert.match(plainReply,/^HTTP\/1\.1 403 /);
  const c=await connect();assert.equal(await c.http(),101);
  const nonce=id(),bootId=id();let sessionId='';
  const request=(type:string,payload:DeviceLinkEnvelope['payload']={},correlationId=''):DeviceLinkEnvelope=>{
   const now=Date.now();return {v:2,type,id:id(),deviceId:principal.deviceId,bootId,generation:1,sessionId,createdAtMs:now,expiresAtMs:now+15000,correlationId,payload};
  };
  const data=(m:DeviceLinkEnvelope)=>Buffer.from(JSON.stringify(m));
  const hello=request('HELLO',{siteId:principal.siteId,model:principal.model,hwRev:principal.hwRev,clientNonce:nonce});const raw=data(hello);
  const first=clientFrame(raw.subarray(0,73),1,false);
  c.socket.write(first.subarray(0,1));c.socket.write(first.subarray(1,4));c.socket.write(first.subarray(4));
  c.socket.write(clientFrame(Buffer.from('ping'),9));c.socket.write(clientFrame(raw.subarray(73),0));
  const pong=await c.frame();assert.equal(pong.opcode,10);assert.equal(pong.body.toString(),'ping');
  const challenge=await c.message();assert.equal(challenge.type,'CHALLENGE');assert.equal(challenge.correlationId,hello.id);sessionId=challenge.sessionId;
  const mac=createHmac('sha256',access).update(`adh-wss-v2\n${principal.deviceId}\n${principal.siteId}\n${bootId}\n1\n${sessionId}\n${nonce}\n${challenge.payload.serverNonce}\n`,'ascii').digest('hex');
  const proof=request('AUTH_PROOF',{mac},challenge.id);c.socket.write(clientFrame(data(proof)));
  assert.equal((await c.message()).correlationId,proof.id);
  const sync=request('SYNC',{pendingCommandId:''});c.socket.write(clientFrame(data(sync)));
  assert.equal((await c.message()).correlationId,sync.id);
  c.socket.write(clientFrame(data(request('READY'))));
  const cmd={id:'00000000-0000-0000-0000-000000000001',siteId:principal.siteId,mappingVersion:'E100' as const,holdMs:200 as const,row:1,column:1,expiresAt:new Date(Date.now()+12000).toISOString()};
  await sdk.issueCommand(principal,cmd);const delivered=await c.message();assert.equal(delivered.type,'COMMAND_DELIVERY');assert.equal(delivered.payload.commandId,cmd.id);
  assert.equal(await sdk.announceOta(principal,manifest),true);
  const announced=await c.message();assert.equal(announced.type,'OTA_AVAILABLE');assert.equal(announced.sessionId,sessionId);
  assert.deepEqual(JSON.parse(JSON.stringify(announced.payload)),{schema:1,available:true,manifest});
  assert.equal((await get(path,'invalid-bearer')).status,401);
  assert.equal((await get(path,'other-device-bearer')).status,404);
  assert.equal((await get('/api/device/v1/firmware/manifest','ready-device-bearer','POST')).status,405);
  for(const invalid of [path+'?different','/artifacts/r1/%66ixture.bin','/artifacts/../artifacts/r1/fixture.bin',path+'/'])
   assert.equal((await get(invalid)).status,404);
  const got=await get(path);assert.equal(got.status,200);assert.equal(got.location,undefined);
  assert.equal(Number(got.length),manifest.image_size);assert.equal(createHash('sha256').update(got.body).digest('hex'),manifest.sha256);
  assert.deepEqual(got.body,image);
  const event=request('EVENT',{eventId:`${bootId}-0000000000000001`,sequence:'1',type:7,uptimeMs:'12',payloadHex:'7b7d'});
  const result=request('COMMAND_RESULT',{commandId:cmd.id,outcome:'not_sent',mechanicalConfirmed:false});
  c.socket.write(Buffer.concat([clientFrame(data(event)),clientFrame(data(result))]));
  assert.equal((await c.message()).correlationId,event.id);assert.equal((await c.message()).correlationId,result.id);
  const badFrames:[Buffer,number][]=[
   [Buffer.from([0x81,0x00]),1002], // unmasked
   [Buffer.from([0x81,0xff]),1009], // claimed 64-bit length, refused before payload/mask
   [clientFrame(Buffer.alloc(4097)),1009],
   [clientFrame(Buffer.from([0xc0,0x80])),1007],
   [clientFrame(Buffer.from('unexpected binary'),2),1003],
   [Buffer.concat([clientFrame(Buffer.from('{'),1,false),...Array.from({length:16},()=>clientFrame(Buffer.alloc(0),0,false))]),1009],
  ];
  for(const [bytes,code] of badFrames){const bad=await connect();assert.equal(await bad.http(),101);bad.socket.write(bytes);await bad.closed(code);}
  const flood=Buffer.concat(Array.from({length:12},()=>clientFrame(data(request('HEARTBEAT')))));
  c.socket.write(flood);await c.closed(1013);
 }finally{
  for(const socket of sockets)socket.destroy();if(secure)await stop(secure);if(plaintext)await stop(plaintext);
  rmSync(temp,{recursive:true,force:true});
 }
});
