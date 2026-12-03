import { type Command, type DeviceEvent, type Outcome, type Principal, type Telemetry } from './protocol.js';
export interface SessionRecord {id:string;bootId:string;generation:number;nonce:string;expiresAt:number;ready:boolean;status?:Telemetry}
export interface CommandRecord {command:Command;state:'queued'|'issued'|'terminal';outcome?:Outcome}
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
}
export interface DeviceStore {
 /** SERIALIZABLE per principal across processes; reject on any failure. Resolve
  * only AFTER durable commit. Callback may be retried: never do external I/O in it.
  * On rejection all writes roll back, including replay reservations. */
 transaction<T>(principal:Principal, work:(tx:DeviceTransaction)=>Promise<T>):Promise<T>;
}
interface State { requests:Set<string>;nonces:Set<string>;sessions:Map<string,SessionRecord>;events:Map<string,DeviceEvent>;commands:Map<string,CommandRecord>;watermark:number }
/** RAM ONLY. Restart loses anti-replay, event ledger and command safety history.
 * NOT a production store, even when running behind TLS. Bounded fail-closed. */
export class MemoryDemoStore implements DeviceStore {
 private states=new Map<string,State>(); private tail:Promise<void>=Promise.resolve();
 constructor(private readonly maxRecords=10000) {}
 async transaction<T>(p:Principal,work:(tx:DeviceTransaction)=>Promise<T>):Promise<T>{
  const previous=this.tail; let release!:()=>void; this.tail=new Promise<void>(r=>{release=r;}); await previous;
  try {
   const key=JSON.stringify([p.siteId,p.deviceId,p.model,p.hwRev]);
   const state:State=structuredClone(this.states.get(key)??{requests:new Set(),nonces:new Set(),sessions:new Map(),events:new Map(),commands:new Map(),watermark:0});
   const capacity=()=>{if(state.requests.size+state.nonces.size+state.sessions.size+state.events.size+state.commands.size>=this.maxRecords)throw new Error('demo_store_capacity');};
   const copy=<V>(v:V):V=>structuredClone(v);
   const tx:DeviceTransaction={
    hasRequest:async id=>state.requests.has(id),addRequest:async id=>{capacity();if(state.requests.has(id))throw new Error('request_unique');state.requests.add(id);},
    hasNonce:async id=>state.nonces.has(id),addNonce:async id=>{capacity();if(state.nonces.has(id))throw new Error('nonce_unique');state.nonces.add(id);},
    getSession:async id=>copy(state.sessions.get(id)),putSession:async s=>{if(!state.sessions.has(s.id))capacity();state.sessions.set(s.id,copy(s));},listSessions:async()=>copy([...state.sessions.values()]),
    getEvent:async id=>copy(state.events.get(id)),insertEvent:async e=>{capacity();if(state.events.has(e.id))throw new Error('event_unique');state.events.set(e.id,copy(e));},
    getCommand:async id=>copy(state.commands.get(id)),putCommand:async c=>{if(!state.commands.has(c.command.id))capacity();state.commands.set(c.command.id,copy(c));},listCommands:async()=>copy([...state.commands.values()]),
    getExpiryWatermark:async()=>state.watermark,setExpiryWatermark:async n=>{state.watermark=n;},
   };
   const result=await work(tx); this.states.set(key,state);return result;
  } finally {release();}
 }
}
