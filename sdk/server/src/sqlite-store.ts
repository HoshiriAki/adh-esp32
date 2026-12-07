import { closeSync, lstatSync, openSync, realpathSync } from 'node:fs';
import { isAbsolute, join, resolve } from 'node:path';
import type { DatabaseSync } from 'node:sqlite';
import { canonicalLinkContent, linkId } from './link-wire.js';
import type { DeviceEvent, Principal } from './protocol.js';
import type { CommandRecord, DeviceStore, DeviceTransaction, LinkAuditRecord, SessionRecord } from './store.js';

export interface SqliteDeviceStoreOptions {
 /** Bound includes durable replay keys and pending business outbox entries. */
 maxRecordsPerPrincipal?:number;
 /** Upper bound for the main database; allow disk headroom for its rollback journal. */
 maxBytes?:number;
}
export type DeviceOutboxEntry =
 | {kind:'event';id:string;event:DeviceEvent}
 | {kind:'result';id:string;record:CommandRecord};
type Kind='request'|'nonce'|'session'|'event'|'command'|'watermark'|'diagnostic'|'log'|'outbox-event'|'outbox-result';
const APP_ID=0x41444832, SCHEMA=1, FILE='device-ledger.sqlite', MAX_RECORD_BYTES=16384;
const tails=new Map<string,Promise<void>>();
const pathKey=(p:string)=>process.platform==='win32'?p.toLowerCase():p;
function exclusive<T>(path:string,work:()=>Promise<T>|T):Promise<T>{
 const previous=tails.get(path)??Promise.resolve();const operation=previous.then(work);
 const tail=operation.then(()=>undefined,()=>undefined);tails.set(path,tail);
 return operation.finally(()=>{if(tails.get(path)===tail)tails.delete(path);});
}
function boundedInt(value:number,min:number,max:number):number {
 if(!Number.isSafeInteger(value)||value<min||value>max)throw new RangeError('sqlite_store_bound');return value;
}
function principalKey(p:Principal):string {
 const fields=[p.siteId,p.deviceId,p.model,p.hwRev];fields.forEach(linkId);return JSON.stringify(fields);
}
function checkFile(path:string):boolean{
 const s=lstatSync(path,{throwIfNoEntry:false});if(!s)return false;
 if(!s.isFile()||s.nlink!==1||(process.platform!=='win32'&&(s.mode&0o077)!==0))throw new Error('sqlite_store_not_private_regular_file');
 return true;
}
function pack(body:unknown):string {
 const encoded=JSON.stringify(body);
 if(typeof encoded!=='string'||Buffer.byteLength(encoded)>MAX_RECORD_BYTES)throw new Error('sqlite_store_record_size');
 return encoded;
}
const SCHEMA_SQL=`
 CREATE TABLE records (
  principal TEXT NOT NULL, kind TEXT NOT NULL, id TEXT NOT NULL, body TEXT NOT NULL,
  PRIMARY KEY (principal,kind,id),
  CHECK (kind IN ('request','nonce','session','event','command','watermark','diagnostic','log','outbox-event','outbox-result')),
  CHECK (length(CAST(body AS BLOB)) <= ${MAX_RECORD_BYTES} AND json_valid(body))
 ) STRICT, WITHOUT ROWID;
 CREATE UNIQUE INDEX one_issued ON records(principal)
  WHERE kind='command' AND json_extract(body,'$.state')='issued';
 CREATE UNIQUE INDEX one_link_ready ON records(principal)
  WHERE kind='session' AND json_extract(body,'$.ready')=1 AND json_type(body,'$.link')='object';
 PRAGMA application_id=${APP_ID};
 PRAGMA user_version=${SCHEMA};
`;

/** Opt-in, local single-host reference ledger. Requires Node >=22.13 with node:sqlite. */
export class SqliteDeviceStore implements DeviceStore {
 #closing?:Promise<void>;#failed=false;
 private constructor(private readonly db:DatabaseSync,private readonly identity:string,private readonly maxRecords:number){}
 static async open(approvedDirectory:string,options:SqliteDeviceStoreOptions={}):Promise<SqliteDeviceStore>{
  if(!isAbsolute(approvedDirectory))throw new Error('sqlite_store_absolute_directory_required');
  const directory=resolve(approvedDirectory);const canonical=realpathSync(directory);const details=lstatSync(directory);
  if(!details.isDirectory()||pathKey(canonical)!==pathKey(directory))throw new Error('sqlite_store_noncanonical_directory');
  if(process.platform!=='win32'&&(details.mode&0o077)!==0)throw new Error('sqlite_store_directory_not_private');
  const path=join(canonical,FILE);const identity=pathKey(path);
  const maxRecords=boundedInt(options.maxRecordsPerPrincipal??10000,1,50000);
  const maxBytes=boundedInt(options.maxBytes??64*1024**2,1024**2,1024**3);
  const {DatabaseSync}=await import('node:sqlite');
  return exclusive(identity,()=>{
   if(!checkFile(path)){
    try{closeSync(openSync(path,'wx',0o600));}catch(error){if((error as NodeJS.ErrnoException).code!=='EEXIST')throw error;checkFile(path);}
   }
   for(const suffix of ['-journal','-wal','-shm'])checkFile(path+suffix);
   const db=new DatabaseSync(path);
   try{
    db.exec('PRAGMA busy_timeout=3000; PRAGMA trusted_schema=OFF;');
    // Never mutate the journal mode of an existing foreign or misconfigured file.
    const mode=db.prepare('PRAGMA journal_mode').get()?.journal_mode;
    if(mode!=='delete')throw new Error('sqlite_store_journal_mode');
    db.exec('PRAGMA synchronous=EXTRA;'); // FULL + directory sync when deleting rollback journal
    if(db.prepare('PRAGMA synchronous').get()?.synchronous!==3)throw new Error('sqlite_store_sync_mode');
    const pageSize=Number(db.prepare('PRAGMA page_size').get()?.page_size);
    const pages=Math.floor(maxBytes/pageSize);
    if(!Number.isSafeInteger(pages)||pages<1||db.prepare(`PRAGMA max_page_count=${pages}`).get()?.max_page_count!==pages)throw new Error('sqlite_store_page_capacity');
    db.exec('BEGIN IMMEDIATE');
    try{
     const id=db.prepare('PRAGMA application_id').get()?.application_id;
     const version=db.prepare('PRAGMA user_version').get()?.user_version;
     if(id===0&&version===0&&db.prepare('SELECT count(*) AS n FROM sqlite_schema').get()?.n===0)db.exec(SCHEMA_SQL);
     else if(id!==APP_ID||version!==SCHEMA)throw new Error('sqlite_store_schema');
     if(db.prepare('PRAGMA quick_check(1)').get()?.quick_check!=='ok')throw new Error('sqlite_store_integrity');
     db.exec('COMMIT');
    }catch(error){try{db.exec('ROLLBACK');}catch{/* Close below, including any remaining transaction. */}throw error;}
    return new SqliteDeviceStore(db,identity,maxRecords);
   }catch(error){db.close();throw error;}
  });
 }
 close():Promise<void>{return this.#closing??=exclusive(this.identity,()=>this.db.close());}
 #run<T>(work:()=>Promise<T>):Promise<T>{
  if(this.#closing||this.#failed)return Promise.reject(new Error('sqlite_store_closed_or_failed'));
  return exclusive(this.identity,async()=>{
   if(this.#failed)throw new Error('sqlite_store_failed');
   this.db.exec('BEGIN IMMEDIATE');
   try{const result=await work();this.db.exec('COMMIT');return result;}
   catch(error){
    try{this.db.exec('ROLLBACK');}catch{this.#failed=true;} // never continue after ambiguous transaction state
    throw error;
   }
  });
 }
 #rows(p:Principal){
  const key=principalKey(p), db=this.db;
  const read=(kind:Kind,id:string)=>db.prepare('SELECT body FROM records WHERE principal=? AND kind=? AND id=?').get(key,kind,id)?.body;
  const one=<T>(kind:Kind,id:string):T|undefined=>{const body=read(kind,id);return body===undefined?undefined:JSON.parse(body as string) as T;};
  const list=<T>(kind:Kind):T[]=>db.prepare('SELECT body FROM records WHERE principal=? AND kind=? ORDER BY id').all(key,kind).map(r=>JSON.parse(r.body as string) as T);
  const put=(kind:Kind,id:string,body:unknown,upsert:boolean)=>{
   if((!upsert||read(kind,id)===undefined)&&Number(db.prepare('SELECT count(*) AS n FROM records WHERE principal=?').get(key)?.n)>=this.maxRecords)throw new Error('sqlite_store_capacity');
   const sql='INSERT INTO records(principal,kind,id,body) VALUES(?,?,?,?)'+(upsert?' ON CONFLICT(principal,kind,id) DO UPDATE SET body=excluded.body':'');
   db.prepare(sql).run(key,kind,id,pack(body));
  };
  return {key,read,one,list,put};
 }
 async transaction<T>(principal:Principal,work:(tx:DeviceTransaction)=>Promise<T>):Promise<T>{
  const p=structuredClone(principal);
  return this.#run(async()=>{
   const {read,one,list,put}=this.#rows(p);let live=true,tainted=false;
   const check=()=>{if(!live)throw new Error('sqlite_store_transaction_ended');};
   const tx:DeviceTransaction={
    hasRequest:async id=>{check();return read('request',id)!==undefined;},addRequest:async id=>{check();put('request',id,true,false);},
    hasNonce:async id=>{check();return read('nonce',id)!==undefined;},addNonce:async id=>{check();put('nonce',id,true,false);},
    getSession:async id=>{check();return one<SessionRecord>('session',id);},putSession:async s=>{check();put('session',s.id,s,true);},
    listSessions:async()=>{check();return list<SessionRecord>('session');},
    getEvent:async id=>{check();return one<DeviceEvent>('event',id);},insertEvent:async e=>{
     check();put('event',e.id,e,false);put('outbox-event',e.id,{kind:'event',id:e.id,event:e} satisfies DeviceOutboxEntry,false);
    },
    getCommand:async id=>{check();return one<CommandRecord>('command',id);},listCommands:async()=>{check();return list<CommandRecord>('command');},
    putCommand:async record=>{
     check();const id=record.command.id;const previous=one<CommandRecord>('command',id);
     if(record.state==='terminal'?!['accepted','not_sent','unknown'].includes(record.outcome??''):record.outcome!==undefined)throw new Error('sqlite_store_command_outcome');
     if(previous){
      if(canonicalLinkContent(previous.command)!==canonicalLinkContent(record.command)||Boolean(previous.link)!==Boolean(record.link)||
         (previous.state==='issued'&&record.state==='queued')||(previous.state==='terminal'&&(record.state!=='terminal'||record.outcome!==previous.outcome)))throw new Error('sqlite_store_command_conflict');
     }
     put('command',id,record,true);
     if(record.state==='terminal'&&previous?.state!=='terminal')put('outbox-result',id,{kind:'result',id,record} satisfies DeviceOutboxEntry,false);
    },
    getExpiryWatermark:async()=>{check();return one<number>('watermark','expiry')??0;},setExpiryWatermark:async value=>{
     check();boundedInt(value,one<number>('watermark','expiry')??0,Number.MAX_SAFE_INTEGER);put('watermark','expiry',value,true);
    },
    getLinkAudit:async(kind,id)=>{check();return one<LinkAuditRecord>(kind,id);},putLinkAudit:async r=>{check();put(r.kind,r.id,r,true);},
   };
   for(const [name,fn] of Object.entries(tx))Object.defineProperty(tx,name,{value:async(...args:unknown[])=>{
    try{return await (fn as (...params:unknown[])=>Promise<unknown>)(...args);}catch(error){tainted=true;throw error;}
   }});
   try{
    const result=await work(Object.freeze(tx));
    if(tainted)throw new Error('sqlite_store_transaction_tainted');return result;
   }finally{live=false;}
  });
 }
 /** Idempotent business consumer only. ACK after the downstream durable commit. */
 readOutbox(principal:Principal,limit=64):Promise<DeviceOutboxEntry[]>{
  const key=principalKey(principal);boundedInt(limit,1,256);
  return this.#run(async()=>this.db.prepare(`SELECT body FROM records WHERE principal=? AND kind IN ('outbox-event','outbox-result')
    ORDER BY kind,id LIMIT ?`).all(key,limit).map(({body})=>JSON.parse(body as string) as DeviceOutboxEntry));
 }
 acknowledgeOutbox(principal:Principal,kind:DeviceOutboxEntry['kind'],id:string):Promise<void>{
  const key=principalKey(principal);
  if(kind!=='event'&&kind!=='result')throw new Error('sqlite_store_outbox_kind');
  return this.#run(async()=>{this.db.prepare('DELETE FROM records WHERE principal=? AND kind=? AND id=?').run(key,'outbox-'+kind,id);});
 }
}
