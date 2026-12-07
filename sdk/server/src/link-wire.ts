import { decodeJson, integer, keys, object, requireThat, text, type JsonObject, type Principal, UUID } from './protocol.js';
const SAFE_ID = /^[A-Za-z0-9_.-]+(?![\s\S])/;

export const DEVICE_LINK_PATH = '/api/device/v2/link';
export const DEVICE_LINK_SUBPROTOCOL = 'adh.v2';
export const DEVICE_LINK_MAX_BYTES = 4096;
const HEX_32 = /^[0-9a-f]{32}$/;
export const HEX_64 = /^[0-9a-f]{64}$/;

export interface DeviceLinkIdentity { deviceId:string;siteId:string;model:string;hwRev:string }
export interface DeviceLinkEnvelope {
 v:2;type:string;id:string;deviceId:string;bootId:string;generation:number;sessionId:string;
 createdAtMs:number;expiresAtMs:number;correlationId:string;payload:JsonObject;
}
export function linkId(value:unknown):asserts value is string {text(value,64,SAFE_ID);}
export function hex32(value:unknown):asserts value is string {text(value,32,HEX_32);}
export function commandId(value:unknown):asserts value is string {text(value,36,UUID);}
export function unixMs(value:unknown):asserts value is number {integer(value,Date.UTC(2025,0,1),Number.MAX_SAFE_INTEGER);}
export function linkPrincipal(p:Principal):void {
 for(const field of [p.deviceId,p.siteId,p.model,p.hwRev])linkId(field);
 requireThat(p.protocol!==0,403,'legacy_disabled');
}
export function decodeDeviceLink(raw:Uint8Array):DeviceLinkEnvelope {
 requireThat(raw.byteLength<=DEVICE_LINK_MAX_BYTES,413,'link_message_size');
 requireThat(!(raw[0]===239&&raw[1]===187&&raw[2]===191),400,'link_utf8_bom');
 const v=decodeJson(raw);
 keys(v,['v','type','id','deviceId','bootId','generation','sessionId','createdAtMs','expiresAtMs','correlationId','payload']);
 requireThat(v.v===2,400,'link_version');text(v.type,32,SAFE_ID);hex32(v.id);linkId(v.deviceId);hex32(v.bootId);integer(v.generation,1);
 if(v.type==='HELLO')requireThat(v.sessionId==='');else hex32(v.sessionId);
 unixMs(v.createdAtMs);unixMs(v.expiresAtMs);requireThat(v.expiresAtMs>v.createdAtMs&&v.expiresAtMs-v.createdAtMs<=120000);
 let nodes=0;
 const validUnicode=(s:string)=>requireThat(!/[\uD800-\uDFFF]/u.test(s),400,'link_unicode');
 const visit=(x:unknown,depth:number):void=>{
  requireThat(++nodes<=192,400,'link_nodes');
  if(x!==null&&typeof x==='object'){
   requireThat(depth<8,400,'link_depth');
   if(Array.isArray(x)){for(const child of x)visit(child,depth+1);}
   else for(const [key,child] of Object.entries(x)){validUnicode(key);visit(child,depth+1);}
  }else if(typeof x==='string')validUnicode(x);
  else if(typeof x==='number')requireThat(Math.abs(x)<=Number.MAX_SAFE_INTEGER);
 };
 visit(v,0);
 if(v.correlationId!=='')hex32(v.correlationId);
 object(v.payload);
 return v as unknown as DeviceLinkEnvelope;
}
export function encodeDeviceLink(value:DeviceLinkEnvelope):Buffer {
 const raw=Buffer.from(JSON.stringify(value),'utf8');decodeDeviceLink(raw);return raw;
}
export function deviceLinkTranscript(deviceId:string,siteId:string,bootId:string,generation:number,sessionId:string,clientNonce:string,serverNonce:string):Buffer {
 linkId(deviceId);linkId(siteId);hex32(bootId);integer(generation,1);hex32(sessionId);hex32(clientNonce);hex32(serverNonce);
 return Buffer.from(`adh-wss-v2\n${deviceId}\n${siteId}\n${bootId}\n${generation}\n${sessionId}\n${clientNonce}\n${serverNonce}\n`,'ascii');
}
/** Stable structural comparison (wire order is not content identity). */
export function canonicalLinkContent(value:unknown):string {
 if(Array.isArray(value))return `[${value.map(canonicalLinkContent).join(',')}]`;
 if(value!==null&&typeof value==='object'){
  const o=value as JsonObject;
  return `{${Object.keys(o).sort().map(k=>JSON.stringify(k)+':'+canonicalLinkContent(o[k])).join(',')}}`;
 }
 return JSON.stringify(value);
}
