import { createHmac, randomBytes, timingSafeEqual } from 'node:crypto';
import { assertSameOriginImageUrl, type EspOtaManifest } from './ota.js';
import type { DeviceOtaCatalog } from './ota-catalog.js';
import { event, integer, keys, object, ProtocolError, requireThat, text, type Command, type JsonObject, type Outcome, type Principal } from './protocol.js';
import type { CommandRecord, DeviceStore, DeviceTransaction, SessionRecord } from './store.js';
import { canonicalLinkContent, commandId, decodeDeviceLink, deviceLinkTranscript, encodeDeviceLink, hex32, HEX_64, linkId, linkPrincipal, unixMs, type DeviceLinkEnvelope, type DeviceLinkIdentity } from './link-wire.js';

export type ResolveDeviceAccessKey = (identity:Readonly<DeviceLinkIdentity>)=>Promise<Uint8Array|null>;
export interface DeviceLinkV2Options {
 store:DeviceStore;origin:string;resolveAccessKey:ResolveDeviceAccessKey;
 /** Same host-local catalog used by DeviceImageServer. No catalog means no OTA announcements. */
 ota?:DeviceOtaCatalog;
 clock?:()=>number;readyLeaseMs?:number;retryMs?:number;maxConnections?:number;maxPendingCommands?:number;
 /** Fixed error category only; input and credentials are never forwarded. */
 onError?:(code:'link_internal_failure')=>void;
}
export type DiagnosticRequest = {scope:'diagnostics'} & (
 {operation:'snapshot'|'health'|'restart'|'logs'} |
 {operation:'log_level';level:number;durationMs:number}
);
/** Host verifies operator permissions; no inbound device frame can invoke this authorization. */
export type AuthorizeDiagnostic = (principal:Readonly<DeviceLinkIdentity>,request:Readonly<DiagnosticRequest>)=>Promise<boolean>;
export interface LinkPeer {send(raw:Buffer):boolean;close(code:number):void}
export interface LinkConnection {receive(raw:Buffer):Promise<void>;ended():void}
const randomId=()=>randomBytes(16).toString('hex');
const keyOf=(p:DeviceLinkIdentity)=>JSON.stringify([p.siteId,p.deviceId,p.model,p.hwRev]);
const commandFields=['id','siteId','mappingVersion','holdMs','row','column','expiresAt'] as const;
const stages={received:1,accepted:2,started:3};
const outcomes=new Set<unknown>(['accepted','not_sent','unknown']);
const handshakingMs=15000;

export function staticDeviceAccessKeys(entries:ReadonlyArray<{principal:DeviceLinkIdentity;key:Uint8Array}>):ResolveDeviceAccessKey {
 const configured=new Map<string,Uint8Array>();
 for(const {principal,key} of entries){
  linkPrincipal(principal);const identity=keyOf(principal);
  requireThat(!configured.has(identity)&&key instanceof Uint8Array&&key.byteLength>0&&key.byteLength<=192);
  configured.set(identity,Uint8Array.from(key));
 }
 return async identity=>{const key=configured.get(keyOf(identity));return key?Uint8Array.from(key):null;};
}

interface Connection {
 peer:LinkPeer;phase:'hello'|'proof'|'sync'|'ready_pending'|'ready';closed:boolean;receiving:boolean;handshakeEnds:number;
 identity?:DeviceLinkIdentity;bootId?:string;generation?:number;sessionId?:string;clientNonce?:string;serverNonce?:string;
 helloId?:string;challengeId?:string;establishedId?:string;syncResultId?:string;baseline?:number;pendingId?:string;legacyPendingId?:string;
 deadline?:NodeJS.Timeout;retry?:NodeJS.Timeout|undefined;delivery?:Attempt;cancel?:Attempt;
}
interface Attempt {commandId:string;ids:Set<string>;lastSentAt:number;
}
interface Lane {tail:Promise<void>;pending:number}

/** Durable R1 link actor. The SDK adapter owns one live actor per principal in a host process. */
export class DeviceLinkV2 {
 readonly #options:DeviceLinkV2Options;
 readonly #clock:()=>number; readonly #lease:number;readonly #retryMs:number;
 readonly #maxConnections:number;readonly #maxPending:number;
 #open=new Set<Connection>();#ready=new Map<string,Connection>();#lanes=new Map<string,Lane>();
 constructor(options:DeviceLinkV2Options){
  this.#options={...options};this.#clock=options.clock??Date.now;this.#lease=options.readyLeaseMs??60000;
  this.#retryMs=options.retryMs??1000;this.#maxConnections=options.maxConnections??256;this.#maxPending=options.maxPendingCommands??64;
  integer(this.#lease,5000,120000);integer(this.#retryMs,250,5000);integer(this.#maxConnections,1,4096);integer(this.#maxPending,1,512);
  assertSameOriginImageUrl(options.origin+'/firmware.bin',options.origin);
  requireThat(!options.ota||options.ota.origin===options.origin,500,'ota_origin_mismatch');
 }
 #now():number{const t=this.#clock();unixMs(t);requireThat(t<=Number.MAX_SAFE_INTEGER-120000,500,'link_clock');return t;}
 #fault():void{try{this.#options.onError?.('link_internal_failure');}catch{/* observer cannot change commit/ACK */}}
 #serialized<T>(p:DeviceLinkIdentity,work:()=>Promise<T>):Promise<T>{
  const key=keyOf(p);let lane=this.#lanes.get(key);
  if(!lane){lane={tail:Promise.resolve(),pending:0};this.#lanes.set(key,lane);}
  requireThat(lane.pending<32,503,'link_business_backpressure');lane.pending++;
  const current=lane;
  const done=current.tail.then(work).finally(()=>{if(--current.pending===0)this.#lanes.delete(key);});
  current.tail=done.then(()=>undefined,()=>undefined);return done;
 }
 #deadline(c:Connection,ms:number):void{
  clearTimeout(c.deadline);c.deadline=setTimeout(()=>this.#close(c,1008),ms).unref();
 }
 #remove(c:Connection):void{
  if(c.closed)return;c.closed=true;this.#open.delete(c);clearTimeout(c.deadline);clearTimeout(c.retry);
  if(c.identity&&this.#ready.get(keyOf(c.identity))===c)this.#ready.delete(keyOf(c.identity));
 }
 #close(c:Connection,code:number):void{if(!c.closed){this.#remove(c);c.peer.close(code);}}
 /** Internal transport binding; use nodeDeviceLinkV2Upgrade on a real TLS server. */
 attachTransport(peer:LinkPeer):LinkConnection|null{
  if(this.#open.size>=this.#maxConnections)return null;
  const c:Connection={peer,phase:'hello',closed:false,receiving:false,handshakeEnds:this.#now()+handshakingMs};
  this.#open.add(c);this.#deadline(c,handshakingMs);
  return {receive:async raw=>{
   if(c.closed)return;
   if(c.receiving){this.#close(c,1013);return;}
   c.receiving=true;
   try{
    const m=decodeDeviceLink(raw);this.#fresh(m);
    if(c.phase==='hello')this.#hello(c,m);
    else {
     // Resolve/verify untrusted credentials before entering the active principal's lane.
     if(c.phase==='proof')await this.#verify(c,m);
     if(!c.closed)await this.#serialized(c.identity!,async()=>{if(!c.closed)await this.#input(c,m);});
    }
   }catch(error){
    if(error instanceof ProtocolError)this.#close(c,error.status===413?1009:error.status===503?1013:1008);
    else{this.#fault();this.#close(c,1011);}
   }finally{c.receiving=false;}
  },ended:()=>this.#remove(c)};
 }
 #fresh(m:DeviceLinkEnvelope):void{
  const now=this.#now();requireThat(m.createdAtMs<=now+5000&&m.expiresAtMs>now&&m.expiresAtMs<=now+120000,409,'link_stale_message');
 }
 #message(c:Connection,type:string,payload:JsonObject,correlationId='',expiresAtMs?:number):DeviceLinkEnvelope{
  const now=this.#now();return {v:2,type,id:randomId(),deviceId:c.identity!.deviceId,bootId:c.bootId!,generation:c.generation!,sessionId:c.sessionId!,createdAtMs:now,expiresAtMs:expiresAtMs??now+15000,correlationId,payload};
 }
 #send(c:Connection,m:DeviceLinkEnvelope):boolean{
  if(c.closed)return false;
  if(!c.peer.send(encodeDeviceLink(m))){this.#close(c,1013);return false;}return true;
 }
 #hello(c:Connection,m:DeviceLinkEnvelope):void{
  requireThat(m.type==='HELLO'&&m.correlationId==='');keys(m.payload,['siteId','model','hwRev','clientNonce']);
  const {siteId,model,hwRev,clientNonce}=m.payload;linkId(siteId);linkId(model);linkId(hwRev);hex32(clientNonce);
  c.identity={deviceId:m.deviceId,siteId,model,hwRev};c.bootId=m.bootId;c.generation=m.generation;c.clientNonce=clientNonce;
  c.sessionId=randomId();c.serverNonce=randomId();c.helloId=m.id;c.phase='proof';
  const challenge=this.#message(c,'CHALLENGE',{serverNonce:c.serverNonce},m.id);c.challengeId=challenge.id;this.#send(c,challenge);
 }
 async #bound(tx:DeviceTransaction,c:Connection,ready:boolean):Promise<SessionRecord>{
  requireThat(!c.closed,409,'link_closed');
  const s=await tx.getSession(c.sessionId!);
  requireThat(s?.link&&s.bootId===c.bootId&&s.generation===c.generation&&s.ready===ready&&s.expiresAt>this.#now(),409,'link_fenced');
  if(ready)requireThat(this.#ready.get(keyOf(c.identity!))===c,409,'link_fenced');
  return s;
 }
 #tuple(c:Connection,m:DeviceLinkEnvelope):void {
  requireThat(m.deviceId===c.identity!.deviceId&&m.bootId===c.bootId&&m.generation===c.generation&&m.sessionId===c.sessionId,409,'link_fenced');
 }
 async #verify(c:Connection,m:DeviceLinkEnvelope):Promise<void>{
  this.#tuple(c,m);const p=c.identity!;
  requireThat(m.type==='AUTH_PROOF'&&m.correlationId===c.challengeId);keys(m.payload,['mac']);text(m.payload.mac,64,HEX_64);
  const resolved=await this.#options.resolveAccessKey(Object.freeze({...p}));
  requireThat(!c.closed&&c.handshakeEnds>this.#now()&&resolved instanceof Uint8Array&&resolved.byteLength>0&&resolved.byteLength<=192,401,'link_authentication');
  const mac=createHmac('sha256',resolved).update(deviceLinkTranscript(p.deviceId,p.siteId,c.bootId!,c.generation!,c.sessionId!,c.clientNonce!,c.serverNonce!)).digest();
  requireThat(timingSafeEqual(mac,Buffer.from(m.payload.mac,'hex')),401,'link_authentication');
 }
 async #input(c:Connection,m:DeviceLinkEnvelope):Promise<void>{
  this.#fresh(m);this.#tuple(c,m);
  const p=c.identity!;const store=this.#options.store;
  if(c.phase==='proof'){
   requireThat(c.handshakeEnds>this.#now(),409,'link_handshake_timeout');
   // Unauthenticated HELLO never writes to the store; proof must bind a fresh challenge.
   c.baseline=await store.transaction(p,async tx=>{
    requireThat(!await tx.hasNonce(c.clientNonce!)&&!await tx.hasRequest(c.helloId!)&&!await tx.hasRequest(m.id)&&c.helloId!==m.id,409,'link_replay');
    const sessions=await tx.listSessions();const latest=latestActivation(sessions);
    await tx.addNonce(c.clientNonce!);await tx.addRequest(c.helloId!);await tx.addRequest(m.id);
    requireThat(!await tx.getSession(c.sessionId!),409,'link_session_collision');
    await tx.putSession({id:c.sessionId!,bootId:c.bootId!,generation:c.generation!,nonce:c.clientNonce!,expiresAt:c.handshakeEnds,ready:false,link:{}});
    return latest?.link?.activation??0;
   });
   delete c.clientNonce;delete c.serverNonce;c.phase='sync';
   const reply=this.#message(c,'SESSION_ESTABLISHED',{},m.id);c.establishedId=reply.id;this.#send(c,reply);return;
  }
  if(c.phase==='sync'){
   requireThat(m.type==='SYNC'&&(m.correlationId===''||m.correlationId===c.establishedId));keys(m.payload,['pendingCommandId']);
   if(m.payload.pendingCommandId!=='')commandId(m.payload.pendingCommandId);
   const pending=m.payload.pendingCommandId as string;
   c.legacyPendingId=await store.transaction(p,async tx=>{
    await this.#bound(tx,c,false);
    if(!pending)return '';
    const old=await tx.getCommand(pending);requireThat(old&&old.state!=='queued',409,'link_unknown_pending');
    return old.link?'':pending;
   });
   c.pendingId=pending;c.phase='ready_pending';
   const reply=this.#message(c,'SYNC_RESULT',{},m.id);c.syncResultId=reply.id;this.#send(c,reply);return;
  }
  if(c.phase==='ready_pending'){
   requireThat(m.type==='READY'&&(m.correlationId===''||m.correlationId===c.syncResultId));keys(m.payload,[]);
   await store.transaction(p,async tx=>{
    const s=await this.#bound(tx,c,false);const sessions=(await tx.listSessions()).filter(x=>x.link);
    const latest=latestActivation(sessions);const activation=latest?.link?.activation??0;
    if(latest?.bootId===s.bootId)requireThat(s.generation>latest.generation,409,'link_stale_generation');
    else{
     requireThat(!sessions.some(x=>x.bootId===s.bootId&&x.link?.activation!==undefined),409,'link_retired_boot');
     requireThat(activation===c.baseline,409,'link_competing_boot');
    }
    requireThat(!c.closed&&activation<Number.MAX_SAFE_INTEGER,409,'link_activation');
    for(const other of sessions)if(other.ready)await tx.putSession({...other,ready:false});
    await tx.putSession({...s,ready:true,expiresAt:this.#now()+this.#lease,link:{activation:activation+1}});
   });
   // Same lane as command dispatch and inbound writes: old peer cannot race this switch.
   const old=this.#ready.get(keyOf(p));if(old&&old!==c)this.#close(old,1008);
   if(c.closed)return;c.phase='ready';this.#ready.set(keyOf(p),c);this.#deadline(c,this.#lease);
   await this.#dispatch(c);return;
  }
  await this.#readyInput(c,m);
 }
 async #readyInput(c:Connection,m:DeviceLinkEnvelope):Promise<void>{
  const payload=m.payload;
  const {reply,terminalId}=await this.#options.store.transaction(c.identity!,async tx=>{
   let reply:{type:string;payload:JsonObject}|undefined;let terminalId:string|undefined;
   const s=await this.#bound(tx,c,true);let link=s.link!;
   switch(m.type){
    case 'HEARTBEAT': keys(payload,[]);requireThat(m.correlationId==='');break;
    case 'COMMAND_RECEIVED':case 'COMMAND_ACCEPTED':case 'COMMAND_STATE': {
     keys(payload,m.type==='COMMAND_STATE'?['commandId','state']:['commandId']);commandId(payload.commandId);
     const old=await tx.getCommand(payload.commandId);requireThat(old?.link&&old.state!=='queued',409,'link_unknown_command');
     if(old.state==='terminal')break;
     if(m.type==='COMMAND_RECEIVED')requireThat(c.delivery?.commandId===payload.commandId&&c.delivery.ids.has(m.correlationId),409,'link_receipt_correlation');
     if(m.correlationId!==''&&m.type==='COMMAND_ACCEPTED')requireThat(c.delivery?.commandId===payload.commandId&&c.delivery.ids.has(m.correlationId),409,'link_receipt_correlation');
     if(m.type==='COMMAND_STATE')requireThat(payload.state==='started'||payload.state==='cancel_refused'||payload.state==='deferred');
     if(payload.state==='cancel_refused'){
      requireThat(old.link.cancelRequested&&c.cancel?.commandId===payload.commandId&&c.cancel.ids.has(m.correlationId));
      if(!old.link.cancelRefused)await tx.putCommand({...old,link:{...old.link,cancelRefused:true}});
      break;
     }
     if(payload.state==='deferred'){
      requireThat(c.delivery?.commandId===payload.commandId&&c.delivery.ids.has(m.correlationId),409,'link_receipt_correlation');break;
     }
     const stage=m.type==='COMMAND_RECEIVED'?'received':m.type==='COMMAND_ACCEPTED'?'accepted':'started';
     if(stages[stage]>(old.link.stage?stages[old.link.stage]:0))await tx.putCommand({...old,link:{...old.link,stage}});
     break;
    }
    case 'COMMAND_RESULT': {
     keys(payload,['commandId','outcome','mechanicalConfirmed']);commandId(payload.commandId);
     requireThat(outcomes.has(payload.outcome)&&payload.mechanicalConfirmed===false);
     const outcome=payload.outcome as Outcome;const old=await tx.getCommand(payload.commandId);
     requireThat(old&&old.state!=='queued'&&(old.link||c.legacyPendingId===payload.commandId),409,'link_unknown_command');
     requireThat(!old.outcome||old.outcome===outcome,409,'link_result_conflict');
     if(old.link){
      if(old.state!=='terminal')await tx.putCommand({...old,state:'terminal',outcome,link:{...old.link,mechanicalConfirmed:false}});
     }else if(!old.reconciledOnLink){
      // Upgrade recovery only: a legacy UUID explicitly surfaced by SYNC is never re-issued over v2.
      await tx.putCommand({...old,state:'terminal',outcome,reconciledOnLink:{mechanicalConfirmed:false}});
     }
     terminalId=payload.commandId;reply={type:'RESULT_ACK',payload:{commandId:payload.commandId,outcome}};break;
    }
    case 'EVENT': {
     keys(payload,['eventId','sequence','type','uptimeMs','payloadHex']);
     const converted=event({version:1,type:'DEVICE_EVENT',sessionId:m.sessionId,generation:m.generation,
      id:payload.eventId,sequence:payload.sequence,eventType:payload.type,uptimeMs:payload.uptimeMs,encoding:'hex',payload:payload.payloadHex});
     const old=await tx.getEvent(converted.id);
     const content=(e:typeof converted)=>JSON.stringify([e.sequence,e.uptimeMs,e.eventType,e.encoding,e.payload]);
     requireThat(!old||content(old)===content(converted),409,'link_event_conflict');
     if(!old)await tx.insertEvent(converted);
     reply={type:'EVENT_ACK',payload:{eventId:converted.id}};break;
    }
    case 'DEVICE_STATUS': {
     // Device capability snapshot is observational, not authority. Envelope bounds apply.
     if(Object.hasOwn(payload,'configRevision'))integer(payload.configRevision);
     link={...link,deviceStatus:payload};break;
    }
    case 'OTA_STATUS': {
     keys(payload,['phase','version','counter','error']);linkId(payload.phase);
     text(payload.version,31,/^[\x21-\x7e]*$/);integer(payload.counter);integer(payload.error,-2147483648,2147483647);
     link={...link,otaStatus:payload};break;
    }
    case 'DIAG_RESPONSE': await acceptDiagnosticResponse(tx,m,this.#now());break;
    case 'LOG_CHUNK': {
     requireThat(m.correlationId==='');validateLogChunk(payload,m.bootId);
     requireThat(tx.getLinkAudit&&tx.putLinkAudit,503,'link_audit_unavailable');
     const id=payload.chunkId as string;const previous=await tx.getLinkAudit('log',id);
     requireThat(!previous||(previous.kind==='log'&&canonicalLinkContent(previous.content)===canonicalLinkContent(payload)),409,'link_log_conflict');
     if(!previous)await tx.putLinkAudit({kind:'log',id,content:payload});
     reply={type:'LOG_ACK',payload:{chunkId:id,lastSeq:payload.lastSeq}};break;
    }
    default: throw new ProtocolError(400,'link_message_type');
   }
   await tx.putSession({...s,link,expiresAt:this.#now()+this.#lease});return {reply,terminalId};
  });
  if(c.closed)return;
  this.#deadline(c,this.#lease);
  if(reply&&!this.#send(c,this.#message(c,reply.type,reply.payload,m.id)))return;
  if(terminalId){
   if(c.pendingId===terminalId)c.pendingId='';
   if(c.delivery?.commandId===terminalId)delete c.delivery;
   if(c.cancel?.commandId===terminalId)delete c.cancel;
   await this.#dispatch(c);
  }
 }
 async issueCommand(principal:Principal,value:Command):Promise<void>{
  linkPrincipal(principal);const p=structuredClone(principal);const c=structuredClone(value);
  commandId(c.id);requireThat(c.siteId===p.siteId,403,'link_site');requireThat(c.mappingVersion==='E100'&&c.holdMs===200);
  integer(c.row,1,10);integer(c.column,1,4);text(c.expiresAt,24,/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z$/);
  const expiry=Date.parse(c.expiresAt);unixMs(expiry);requireThat(new Date(expiry).toISOString()===c.expiresAt);
  const immutable:Command={id:c.id,siteId:c.siteId,mappingVersion:'E100',holdMs:200,row:c.row,column:c.column,expiresAt:c.expiresAt};
  await this.#serialized(p,async()=>{
   await this.#options.store.transaction(p,async tx=>{
    const old=await tx.getCommand(c.id);
    if(old){requireThat(old.link&&commandFields.every(k=>old.command[k]===c[k]),409,'link_command_immutable');return;}
    const now=this.#now();requireThat(expiry>now&&expiry-now<=17000,409,'link_command_ttl');
    requireThat(expiry>await tx.getExpiryWatermark(),409,'link_expiry_watermark');
    const records=await tx.listCommands();requireThat(records.filter(r=>r.state==='issued'||(r.link&&r.state==='queued'&&Date.parse(r.command.expiresAt)>now)).length<this.#maxPending,503,'link_queue_full');
    await tx.putCommand({command:immutable,state:'queued',link:{}});await tx.setExpiryWatermark(expiry);
   });
   await this.#flush(p);
  });
 }
 async cancelCommand(principal:Principal,id:string):Promise<void>{
  linkPrincipal(principal);commandId(id);const p=structuredClone(principal);
  await this.#serialized(p,async()=>{
   await this.#options.store.transaction(p,async tx=>{
    const old=await tx.getCommand(id);requireThat(old?.link,409,'link_unknown_command');
    if(old.state==='queued')await tx.putCommand({...old,state:'terminal',outcome:'not_sent',link:{cancelRequested:true,mechanicalConfirmed:false}});
    else if(old.state==='issued'&&!old.link.cancelRequested)await tx.putCommand({...old,link:{...old.link,cancelRequested:true}});
   });
   await this.#flush(p);
  });
 }
 async #flush(p:DeviceLinkIdentity):Promise<void>{
  const c=this.#ready.get(keyOf(p));if(c)await this.#safeDispatch(c);
 }
 async #safeDispatch(c:Connection):Promise<void>{
  try{await this.#dispatch(c);}catch(error){
   if(error instanceof ProtocolError)this.#close(c,1008);else{this.#fault();this.#close(c,1011);}
  }
 }
 #scheduleRetry(c:Connection,delay=this.#retryMs):void{
  if(c.closed)return;
  c.retry=setTimeout(()=>{
   c.retry=undefined;
   void Promise.resolve().then(()=>this.#serialized(c.identity!,()=>this.#safeDispatch(c))).catch(()=>this.#close(c,1013));
  },Math.ceil(delay)).unref();
 }
 async #dispatch(c:Connection):Promise<void>{
  if(c.closed)return;
  clearTimeout(c.retry);c.retry=undefined;
  const decision=await this.#options.store.transaction(c.identity!,async tx=>{
   await this.#bound(tx,c,true);const records=await tx.listCommands();const now=this.#now();
   const issued=records.filter(r=>r.state==='issued');requireThat(issued.length<=1,409,'link_issued_invariant');
   const old=issued[0];
   if(old){
    if(old.link?.cancelRequested)return old.link.cancelRefused?undefined:{record:old,cancel:true};
    if(old.link&&!old.link.stage&&!c.pendingId&&eligible(old,now))return {record:old,cancel:false};
    return;
   }
   if(c.pendingId||records.some(r=>(r.link||r.reconciledOnLink)&&r.outcome==='unknown'))return;
   // A retained UNKNOWN is an operator-review hold, never authorization for a later actuation.
   const next=records.filter(r=>r.link&&r.state==='queued'&&eligible(r,now)).sort((a,b)=>Date.parse(a.command.expiresAt)-Date.parse(b.command.expiresAt))[0];
   if(next){await tx.putCommand({...next,state:'issued'});return {record:next,cancel:false};}
  });
  if(!decision||c.closed)return;
  const {command:q}=decision.record;
  if(decision.cancel){
   if(c.cancel?.commandId!==q.id)c.cancel={commandId:q.id,ids:new Set(),lastSentAt:-Infinity};
   const attempt=c.cancel;
   if(attempt.ids.size>=4)return; // reconnect may attempt again; no timeout settles an issued command
   const delay=attempt.lastSentAt+this.#retryMs-performance.now();
   if(delay>0){this.#scheduleRetry(c,delay);return;}
   const m=this.#message(c,'COMMAND_CANCEL',{commandId:q.id});attempt.ids.add(m.id);attempt.lastSentAt=performance.now();
   if(this.#send(c,m)&&attempt.ids.size<4)this.#scheduleRetry(c);
   return;
  }
  const expiry=Date.parse(q.expiresAt);
  if(!eligible(decision.record,this.#now()))return;
  if(c.delivery?.commandId!==q.id)c.delivery={commandId:q.id,ids:new Set(),lastSentAt:-Infinity};
  const attempt=c.delivery;
  if(attempt.ids.size>=80)return;
  const delay=attempt.lastSentAt+this.#retryMs-performance.now();
  if(delay>0){this.#scheduleRetry(c,delay);return;}
  const m=this.#message(c,'COMMAND_DELIVERY',{
   commandId:q.id,idempotencyKey:q.id,siteId:q.siteId,mappingVersion:'E100',row:q.row,column:q.column,holdMs:200,expiresAtMs:expiry,
  },'',expiry);
  if(m.createdAtMs>=expiry||expiry-m.createdAtMs>17000)return;
  attempt.ids.add(m.id);attempt.lastSentAt=performance.now();
  if(this.#send(c,m))this.#scheduleRetry(c);
 }
 async #notify(principal:Principal,type:string,payload:JsonObject):Promise<boolean>{
  linkPrincipal(principal);const p=structuredClone(principal);
  return this.#serialized(p,async()=>{
   const c=this.#ready.get(keyOf(p));if(!c)return false;
   const session=await this.#options.store.transaction(p,tx=>this.#bound(tx,c,true));
    if(c.closed||c.phase!=='ready'||this.#ready.get(keyOf(p))!==c||session.expiresAt<=this.#now())return false;
   return this.#send(c,this.#message(c,type,payload));
  });
 }
 /** Health only; not a receipt, readiness indication or command scheduler. */
 async heartbeat(principal:Principal):Promise<boolean>{return this.#notify(principal,'HEARTBEAT',{});}
 /** Trusted host only: only a cataloged release for this exact READY principal can be sent. */
 async announceOta(principal:Principal,value:EspOtaManifest):Promise<boolean>{
  linkPrincipal(principal);
  const manifest=this.#options.ota?.forAnnouncement(principal,value);
  if(!manifest)return false;
  return this.#notify(principal,'OTA_AVAILABLE',{schema:1,available:true,manifest});
 }
 /** Notification only; does not write device config or transmit trust material. */
 async announceConfig(principal:Principal,revision:number):Promise<boolean>{
  integer(revision,1);return this.#notify(principal,'CONFIG_UPDATE',{revision});
 }
 async requestDiagnostic(principal:Principal,request:DiagnosticRequest,authorize:AuthorizeDiagnostic,ttlMs=10000):Promise<string|null>{
  linkPrincipal(principal);const p=structuredClone(principal);const dto=structuredClone(request);validateDiagnosticRequest(dto);
  integer(ttlMs,1000,30000);
  requireThat(await authorize(Object.freeze({...p}),Object.freeze(dto)),403,'link_diagnostic_denied');
  return this.#serialized(p,async()=>{
   const c=this.#ready.get(keyOf(p));if(!c)return null;
   const payload:JsonObject={...dto};const m=this.#message(c,'DIAG_REQUEST',payload,'',this.#now()+ttlMs);
   await this.#options.store.transaction(p,async tx=>{
    await this.#bound(tx,c,true);requireThat(tx.getLinkAudit&&tx.putLinkAudit,503,'link_audit_unavailable');
    requireThat(!await tx.getLinkAudit('diagnostic',m.id),409,'link_audit_collision');
    await tx.putLinkAudit({kind:'diagnostic',id:m.id,sessionId:m.sessionId,expiresAtMs:m.expiresAtMs,request:payload});
   });
   if(m.expiresAtMs<=this.#now())return null;
   return this.#send(c,m)?m.id:null;
  });
 }
}

function latestActivation(sessions:SessionRecord[]):SessionRecord|undefined {
 let result:SessionRecord|undefined;
 for(const s of sessions)if(s.link?.activation!==undefined&&s.link.activation>(result?.link?.activation??0))result=s;
 return result;
}
function eligible(r:CommandRecord,now:number):boolean {
 const expiry=Date.parse(r.command.expiresAt);return expiry>now&&expiry-now<=17000;
}
function uint64(value:unknown):bigint {
 text(value,20,/^(0|[1-9][0-9]{0,19})$/);const n=BigInt(value);requireThat(n<=0xffffffffffffffffn);return n;
}
function validateDiagnosticRequest(value:DiagnosticRequest):void {
 const dto=object(value);requireThat(dto.scope==='diagnostics');
 switch(dto.operation){
  case 'snapshot':case 'health':case 'restart':case 'logs':keys(dto,['scope','operation']);break;
  case 'log_level':keys(dto,['scope','operation','level','durationMs']);integer(dto.level,0,4);integer(dto.durationMs,1000,60000);break;
  default:throw new ProtocolError(400,'link_invalid_diagnostic');
 }
}
async function acceptDiagnosticResponse(tx:DeviceTransaction,m:DeviceLinkEnvelope,now:number):Promise<void>{
 const payload=m.payload;keys(payload,['operation','status','details']);object(payload.details);
 requireThat(['ok','denied','busy','invalid'].includes(payload.status as string));
 requireThat(m.correlationId!==''&&tx.getLinkAudit&&tx.putLinkAudit,409,'link_diagnostic_correlation');
 const old=await tx.getLinkAudit('diagnostic',m.correlationId);
 requireThat(old?.kind==='diagnostic'&&old.sessionId===m.sessionId&&now<old.expiresAtMs&&m.createdAtMs<old.expiresAtMs&&old.request.operation===payload.operation,409,'link_diagnostic_correlation');
 requireThat(!old.response||canonicalLinkContent(old.response)===canonicalLinkContent(payload),409,'link_diagnostic_conflict');
 if(!old.response)await tx.putLinkAudit({...old,response:payload});
}
const logEvents=new Set(['runtime_started','session_ready','route_promoted','diag_denied','diag_accepted','log_level_restored','session_lost']);
function validateLogChunk(p:JsonObject,bootId:string):void {
 keys(p,['chunkId','firstSeq','lastSeq','records']);linkId(p.chunkId);const first=uint64(p.firstSeq),last=uint64(p.lastSeq);
 requireThat(first>0n&&last>=first&&Array.isArray(p.records)&&p.records.length>0&&p.records.length<=16);
 let previous=0n;
 for(const r of p.records){
  const item=object(r);keys(item,['bootId','seq','uptimeMs','component','level','event']);requireThat(item.bootId===bootId);const seq=uint64(item.seq);
  uint64(item.uptimeMs);requireThat(item.component==='r1_worker'&&item.level==='INFO'&&logEvents.has(item.event as string));
  requireThat(seq>previous&&seq>=first&&seq<=last);previous=seq;
 }
 requireThat(uint64(object(p.records[0]).seq)===first&&previous===last);
}
