// DEMO ONLY: replace MemoryDemoStore with a durable database adapter before use.
import { createServer } from 'node:https';
import { readFileSync } from 'node:fs';
import { DeviceServer, MemoryDemoStore, nodeHandler, staticBearerAuth } from '../src/index.js';
function env(name:string):string {const v=process.env[name];if(!v)throw new Error(`Missing ${name}`);return v;}
const sdk=new DeviceServer({
 origin:env('DEVICE_ORIGIN'),store:new MemoryDemoStore(),
 authenticate:staticBearerAuth([{token:env('DEVICE_TOKEN'),principal:{deviceId:env('DEVICE_ID'),siteId:env('DEVICE_SITE'),model:env('DEVICE_MODEL'),hwRev:env('DEVICE_HW_REV')}}]),
 // Receive actual storage errors without ever logging credentials/request bodies.
 onError:()=>{console.error('Device SDK internal/storage failure');},
});
const server=createServer({cert:readFileSync(env('TLS_CERT_FILE')),key:readFileSync(env('TLS_KEY_FILE')),minVersion:'TLSv1.2',maxHeaderSize:8192},nodeHandler(sdk));
server.requestTimeout=10000;server.headersTimeout=10000;server.maxRequestsPerSocket=32;
server.listen(Number(process.env.PORT??8443),'127.0.0.1',()=>console.log('RAM-only HTTPS demonstration; not production durable storage'));
