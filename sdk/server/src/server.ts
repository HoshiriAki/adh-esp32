import { createHash, randomBytes, timingSafeEqual } from 'node:crypto';
import { type EspOtaManifest, parseEspOtaManifest, assertSameOriginImageUrl } from './ota.js';
import { isDeviceImagePath, type DeviceOtaCatalog } from './ota-catalog.js';
import { command, common, decodeJson, event, hello, integer, keys, manifestRequest, ProtocolError, report, requireThat, text, UUID, validatePrincipal, type Command, type DeviceEvent, type ManifestRequest, type Outcome, type Principal } from './protocol.js';
import { type DeviceStore, type DeviceTransaction, type SessionRecord } from './store.js';
import { linkPrincipal } from './link-wire.js';
export interface SdkRequest {method:string;path:string;authorization:string|undefined;body:Uint8Array;contentType?:string}
export interface SdkResponse {status:number;headers:Record<string,string>;body:Uint8Array}
export type Authenticate=(bearer:string)=>Promise<Principal|null>;
interface OtaImageLookup {
 image(principal:Principal,path:string):{bytes:Uint8Array;manifest:EspOtaManifest}|null|Promise<{bytes:Uint8Array;manifest:EspOtaManifest}|null>;
}
/** Legacy HTTP provider; R1 uses DeviceOtaCatalog, not manifest polling. */
export interface OtaProvider extends OtaImageLookup {
 manifest(principal:Principal,request:ManifestRequest):Promise<EspOtaManifest|null>;
}
export interface SdkOptions {store:DeviceStore;authenticate:Authenticate;origin:string;ota?:OtaProvider;leaseMs?:number;clock?:()=>number;onError?:(error:unknown)=>void}
export function staticBearerAuth(entries:ReadonlyArray<{token:string;principal:Principal}>):Authenticate {
 const configured=entries.map(({token,principal})=>{text(token,192,/^[\x21-\x7e]{1,192}$/);validatePrincipal(principal);return {digest:createHash('sha256').update(token).digest(),principal:structuredClone(principal)};});
 return async token=>{const digest=createHash('sha256').update(token).digest();let found:Principal|null=null;for(const e of configured)if(timingSafeEqual(digest,e.digest)){requireThat(!found,500,'ambiguous_credential');found=e.principal;}return found?structuredClone(found):null;};
}
const json=(status:number,body:unknown):SdkResponse=>({status,headers:{'content-type':'application/json','cache-control':'no-store'},body:Buffer.from(JSON.stringify(body))});
async function firmwareImage(origin:string,ota:OtaImageLookup|undefined,p:Principal,path:string,body:Uint8Array):Promise<SdkResponse>{
 requireThat(body.length===0);
 const image=await ota?.image(p,path);requireThat(image,404,'not_found');
 const manifest=parseEspOtaManifest(image.manifest);assertSameOriginImageUrl(manifest.url,origin);
 requireThat(manifest.url===origin+path&&image.bytes instanceof Uint8Array&&image.bytes.byteLength===manifest.image_size,500,'image_integrity');
 const bytes=Buffer.from(image.bytes);
 requireThat(createHash('sha256').update(bytes).digest('hex')===manifest.sha256,500,'image_integrity');
 return {status:200,headers:{'content-type':'application/octet-stream','content-length':String(bytes.length),'cache-control':'no-store'},body:bytes};
}
function requestPath(path:string):void {
 requireThat(path.startsWith('/')&&!/[?#\\\x00-\x20]/.test(path)&&path.length<=256,404,'not_found');
}
async function authenticateBearer(auth:Authenticate,header:string|undefined):Promise<Principal>{
 requireThat(/^Bearer [\x21-\x7e]{1,192}$/.test(header??''),401,'unauthorized');
 const p=await auth(header!.slice(7));requireThat(p,401,'unauthorized');return p;
}
export interface DeviceImageServerOptions extends Pick<SdkOptions,'origin'|'authenticate'|'onError'> {ota?:DeviceOtaCatalog}
/** GET-only HTTPS data plane for R1. It never handles command/session/manifest POSTs. */
export class DeviceImageServer {
 private readonly options:Readonly<DeviceImageServerOptions>;
 constructor(options:DeviceImageServerOptions){
  assertSameOriginImageUrl(options.origin+'/firmware.bin',options.origin);
  requireThat(!options.ota||options.ota.origin===options.origin,500,'ota_origin_mismatch');
  this.options={...options};
 }
 async handle(request:SdkRequest):Promise<SdkResponse>{
  try{
   requireThat(request.method==='GET',405,'get_required');requestPath(request.path);
   requireThat(isDeviceImagePath(request.path)&&this.options.origin.length+request.path.length<256,404,'not_found');
   const p=await authenticateBearer(this.options.authenticate,request.authorization);
   linkPrincipal(p);return await firmwareImage(this.options.origin,this.options.ota,p,request.path,request.body);
  }catch(error){
   if(error instanceof ProtocolError)return json(error.status,{error:error.code});
   try{this.options.onError?.(new Error('firmware_image_failure'));}catch{/* observer cannot alter response */}
   return json(500,{error:'internal_error'});
  }
 }
}
function ack(b:{version:1;deviceId:string;bootId:string;generation:number;sessionNonce:string;requestId:string},type:string,sessionId:string){return {version:1,type,deviceId:b.deviceId,bootId:b.bootId,generation:b.generation,sessionNonce:b.sessionNonce,requestId:b.requestId,sessionId};}
const eventContent=(e:DeviceEvent)=>JSON.stringify([e.sequence,e.uptimeMs,e.eventType,e.encoding,e.payload]);
/** Legacy HTTP protocol v0/v1 only; do not mount on the R1 control plane. */
export class DeviceServer {
 private readonly now:()=>number;private readonly lease:number;private readonly origin:string;
 constructor(private readonly options:SdkOptions){this.now=options.clock??Date.now;this.lease=options.leaseMs??60000;integer(this.lease,5000,120000);assertSameOriginImageUrl(options.origin+'/firmware.bin',options.origin);this.origin=options.origin;}
 private async session(tx:DeviceTransaction,id:string,generation?:number,allowPending=false):Promise<SessionRecord>{
  const s=await tx.getSession(id);requireThat(s&&!s.link&&s.expiresAt>this.now()&&(allowPending||s.ready)&&(generation===undefined||generation===s.generation),409,'invalid_session');return s;
 }
 private async readyForPoll(tx:DeviceTransaction,p:Principal):Promise<void>{if(p.protocol===0)return;const sessions=await tx.listSessions();requireThat(sessions.some(s=>!s.link&&s.ready&&s.expiresAt>this.now()),409,'session_not_ready');}
 /** Business-only issuance API, never exposed as a device HTTP endpoint. UUID,
  * coordinates, mapping, hold and expiry immutable forever. */
 async issueCommand(principal:Principal,value:Command):Promise<void>{
  validatePrincipal(principal);const c=structuredClone(value);const expiry=command(c);requireThat(c.siteId===principal.siteId,403,'identity_mismatch');
  await this.options.store.transaction(principal,async tx=>{
   const old=await tx.getCommand(c.id);if(old){requireThat(!old.link&&['id','siteId','mappingVersion','holdMs','row','column','expiresAt'].every(k=>old.command[k as keyof Command]===c[k as keyof Command]),409,'command_immutable');return;}
   const now=this.now();requireThat(expiry>now&&expiry-now<=17000,409,'command_ttl');requireThat(expiry>await tx.getExpiryWatermark(),409,'expiry_watermark');
   await tx.putCommand({command:c,state:'queued'});await tx.setExpiryWatermark(expiry);
  });
 }
 async handle(request:SdkRequest):Promise<SdkResponse>{
  try {
   requireThat(/^Bearer [\x21-\x7e]{1,192}$/.test(request.authorization??''),401,'unauthorized');
   const p=await this.options.authenticate(request.authorization!.slice(7));requireThat(p,401,'unauthorized');validatePrincipal(p);
   requireThat(request.path.startsWith('/')&&!/[?#\\\x00-\x20]/.test(request.path)&&request.path.length<=256,404,'not_found');
   if(request.method==='GET'){
    requireThat(p.protocol!==0,403,'legacy_disabled');
    return await firmwareImage(this.origin,this.options.ota,p,request.path,request.body);
   }
   requireThat(request.method==='POST',405,'post_required');requireThat(/^application\/json(?:;\s*charset=utf-8)?$/i.test(request.contentType??''),415,'json_required');
   const b=decodeJson(request.body);const path=request.path;
   if(path.startsWith('/api/device/v1/'))requireThat(p.protocol!==0,403,'legacy_disabled');
   if(path==='/api/device/v1/session/bootstrap'){
    const h=hello(b);requireThat(h.deviceId===p.deviceId&&h.model===p.model&&h.hwRev===p.hwRev,403,'identity_mismatch');
    return await this.options.store.transaction(p,async tx=>{
     requireThat(!await tx.hasRequest(h.requestId),409,'replayed_request');requireThat(!await tx.hasNonce(h.sessionNonce),409,'replayed_nonce');
     const id=randomBytes(24).toString('hex');await tx.addRequest(h.requestId);await tx.addNonce(h.sessionNonce);
     await tx.putSession({id,bootId:h.bootId,generation:h.generation,nonce:h.sessionNonce,ready:false,expiresAt:this.now()+30000});
     return json(200,ack(h,'SERVER_HELLO_ACK',id));
    });
   }
   if(path==='/api/device/v1/session/ready'){
    const r=report(b);requireThat(r.deviceId===p.deviceId,403,'identity_mismatch');return await this.options.store.transaction(p,async tx=>{
     requireThat(!await tx.hasRequest(r.requestId),409,'replayed_request');const s=await this.session(tx,r.sessionId,r.generation,true);
     requireThat(s.bootId===r.bootId&&s.nonce===r.sessionNonce,409,'invalid_session');await tx.addRequest(r.requestId);
     await tx.putSession({...s,ready:true,status:r.status,expiresAt:this.now()+this.lease});return json(200,{...ack(r,'SERVER_REPORT_ACK',s.id),leaseMs:this.lease});
    });
   }
   if(path==='/api/device/v1/events'){
    const e=event(b);return await this.options.store.transaction(p,async tx=>{
     await this.session(tx,e.sessionId,e.generation);const old=await tx.getEvent(e.id);requireThat(!old||eventContent(old)===eventContent(e),409,'event_id_conflict');
     if(!old)await tx.insertEvent(e);return json(200,{version:1,type:'EVENT_ACK',sessionId:e.sessionId,generation:e.generation,id:e.id});
    });
   }
   if(path==='/api/device/v1/firmware/manifest'){
    const m=manifestRequest(b);await this.options.store.transaction(p,async tx=>{await this.session(tx,m.session_id);});
    const manifest=await this.options.ota?.manifest(p,m);if(!manifest)return json(200,{schema:1,available:false});
    const checked=parseEspOtaManifest(manifest);assertSameOriginImageUrl(checked.url,this.origin);requireThat(checked.target===m.target&&checked.release_counter>m.release_counter,500,'invalid_release');return json(200,{schema:1,available:true,manifest:checked});
   }
   const prefix='/api/lockers/gateway/'+p.siteId+'/';
   if(path===prefix+'poll'){
    keys(b,[]);return await this.options.store.transaction(p,async tx=>{
     await this.readyForPoll(tx,p);const records=await tx.listCommands();
     // Never lease a later command while one result is unresolved. A lost poll
     // reply is not proof that FC10 was not sent: issued is deliberately one-shot.
     if(records.some(r=>r.state==='issued'))return json(200,{command:null});
     const next=records.filter(r=>!r.link&&r.state==='queued'&&Date.parse(r.command.expiresAt)>this.now()&&Date.parse(r.command.expiresAt)-this.now()<=17000).sort((a,b)=>Date.parse(a.command.expiresAt)-Date.parse(b.command.expiresAt))[0];
     if(!next)return json(200,{command:null});await tx.putCommand({...next,state:'issued'});return json(200,{command:next.command});
    });
   }
   if(path.startsWith(prefix+'commands/')&&path.endsWith('/result')){
    const id=path.slice((prefix+'commands/').length,-'/result'.length);text(id,36,UUID);keys(b,['outcome']);requireThat(['accepted','not_sent','unknown'].includes(b.outcome as string));const outcome=b.outcome as Outcome;
    // Pending receipts may arrive without a current v1 session. The principal
    // still owns this exact site/device and the command must have been issued.
    return await this.options.store.transaction(p,async tx=>{
     const old=await tx.getCommand(id);requireThat(old&&!old.link&&old.state!=='queued',409,'unknown_command');requireThat(!old.outcome||old.outcome===outcome,409,'result_conflict');
     await tx.putCommand({...old,state:'terminal',outcome});return json(200,{operation:{id,status:{accepted:'completed',not_sent:'failed',unknown:'needs_review'}[outcome]}});
    });
   }
   throw new ProtocolError(404,'not_found');
  } catch(error) {if(error instanceof ProtocolError)return json(error.status,{error:error.code});this.options.onError?.(error);return json(500,{error:'internal_error'});}
 }
}
