import { type Command, type DeviceEvent, type Outcome, type Principal, type Telemetry } from './protocol.js';
import { type JsonObject } from './protocol.js';
export interface SessionRecord {
 id:string;bootId:string;generation:number;nonce:string;expiresAt:number;ready:boolean;status?:Telemetry;
 /** v2 sessions are disjoint from the old HTTP lease. Activation sequence is immutable. */
 link?:{activation?:number;deviceStatus?:JsonObject;otaStatus?:JsonObject};
}
export interface CommandRecord {
 command:Command;state:'queued'|'issued'|'terminal';outcome?:Outcome;
 /** Result-only migration of a legacy issued/terminal UUID, still on the legacy lane. */
 reconciledOnLink?:{mechanicalConfirmed:false};
 /** Absent only on the old HTTP lane. Never switch a command between lanes. */
 link?:{stage?:'received'|'accepted'|'started';cancelRequested?:true;cancelRefused?:true;mechanicalConfirmed?:false};
}
/** Store sanitized diagnostic requests/results and deduplicated log chunks. */
export type LinkAuditRecord =
 | {kind:'diagnostic';id:string;sessionId:string;expiresAtMs:number;request:JsonObject;response?:JsonObject}
 | {kind:'log';id:string;content:JsonObject};
/** All methods are scoped to the authenticated principal. Return detached snapshots.
 * Implement atomic unique constraints, not check-then-write outside transaction.
 * See STORAGE.md for normative isolation, crash, retention and outbox requirements. */
export interface DeviceTransaction {
 hasRequest(id:string):Promise<boolean>; addRequest(id:string):Promise<void>;
 hasNonce(nonce:string):Promise<boolean>; addNonce(nonce:string):Promise<void>;
 getSession(id:string):Promise<SessionRecord|undefined>; putSession(session:SessionRecord):Promise<void>;
 listSessions():Promise<SessionRecord[]>;
 getEvent(id:string):Promise<DeviceEvent|undefined>; insertEvent(event:DeviceEvent):Promise<void>;
 getCommand(id:string):Promise<CommandRecord|undefined>; putCommand(record:CommandRecord):Promise<void>; listCommands():Promise<CommandRecord[]>;
 getExpiryWatermark():Promise<number>; setExpiryWatermark(expiryMs:number):Promise<void>;
 /** Required to enable remote diagnostics/log ACKs on v2; legacy stores can omit. */
 getLinkAudit?(kind:LinkAuditRecord['kind'],id:string):Promise<LinkAuditRecord|undefined>;
 putLinkAudit?(record:LinkAuditRecord):Promise<void>;
}
export interface DeviceStore {
 /** SERIALIZABLE per principal across processes; reject on any failure. Resolve
  * only AFTER durable commit. Callback may be retried: never do external I/O in it.
  * On rejection all writes roll back, including replay reservations. */
 transaction<T>(principal:Principal, work:(tx:DeviceTransaction)=>Promise<T>):Promise<T>;
}
interface State { requests:Set<string>;nonces:Set<string>;sessions:Map<string,SessionRecord>;events:Map<string,DeviceEvent>;commands:Map<string,CommandRecord>;audit:Map<string,LinkAuditRecord>;watermark:number }
/** RAM ONLY. Restart loses anti-replay, event ledger and command safety history.
 * NOT a production store, even when running behind TLS. Bounded fail-closed. */
export class MemoryDemoStore implements DeviceStore {
 private states=new Map<string,State>(); private tail:Promise<void>=Promise.resolve();
 constructor(private readonly maxRecords=10000) {}
 async transaction<T>(p:Principal,work:(tx:DeviceTransaction)=>Promise<T>):Promise<T>{
  const previous=this.tail; let release!:()=>void; this.tail=new Promise<void>(r=>{release=r;}); await previous;
  try {
   const key=JSON.stringify([p.siteId,p.deviceId,p.model,p.hwRev]);
   const state:State=structuredClone(this.states.get(key)??{requests:new Set(),nonces:new Set(),sessions:new Map(),events:new Map(),commands:new Map(),audit:new Map(),watermark:0});
   const capacity=()=>{if(state.requests.size+state.nonces.size+state.sessions.size+state.events.size+state.commands.size+state.audit.size>=this.maxRecords)throw new Error('demo_store_capacity');};
   const copy=<V>(v:V):V=>structuredClone(v);
   const tx:DeviceTransaction={
    hasRequest:async id=>state.requests.has(id),addRequest:async id=>{capacity();if(state.requests.has(id))throw new Error('request_unique');state.requests.add(id);},
    hasNonce:async id=>state.nonces.has(id),addNonce:async id=>{capacity();if(state.nonces.has(id))throw new Error('nonce_unique');state.nonces.add(id);},
    getSession:async id=>copy(state.sessions.get(id)),putSession:async s=>{if(!state.sessions.has(s.id))capacity();state.sessions.set(s.id,copy(s));},listSessions:async()=>copy([...state.sessions.values()]),
    getEvent:async id=>copy(state.events.get(id)),insertEvent:async e=>{capacity();if(state.events.has(e.id))throw new Error('event_unique');state.events.set(e.id,copy(e));},
    getCommand:async id=>copy(state.commands.get(id)),putCommand:async c=>{if(!state.commands.has(c.command.id))capacity();state.commands.set(c.command.id,copy(c));},listCommands:async()=>copy([...state.commands.values()]),
    getExpiryWatermark:async()=>state.watermark,setExpiryWatermark:async n=>{state.watermark=n;},
    getLinkAudit:async(kind,id)=>copy(state.audit.get(JSON.stringify([kind,id]))),
    putLinkAudit:async record=>{const k=JSON.stringify([record.kind,record.id]);if(!state.audit.has(k))capacity();state.audit.set(k,copy(record));},
   };
   const result=await work(tx); this.states.set(key,state);return result;
  } finally {release();}
 }
}
