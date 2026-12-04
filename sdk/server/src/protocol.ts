import { isIP } from 'node:net';
export class ProtocolError extends Error {
  constructor(readonly status: number, readonly code: string) { super(code); }
}
export function requireThat(ok: unknown, status = 400, code = 'invalid_request'): asserts ok {
  if (!ok) throw new ProtocolError(status, code);
}
export type JsonObject = Record<string, unknown>;
export const IDENT = /^[A-Za-z0-9_.-]+$/;
export const UUID = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/;
export function object(v: unknown): JsonObject { requireThat(v !== null && typeof v === 'object' && !Array.isArray(v)); return v as JsonObject; }
export function keys(v: JsonObject, names: string[]): void { requireThat(Object.keys(v).every(k => names.includes(k)) && names.every(k => Object.hasOwn(v, k))); }
export function integer(v: unknown, lo = 0, hi = 0xffffffff): asserts v is number { requireThat(typeof v === 'number' && Number.isInteger(v) && v >= lo && v <= hi); }
export function text(v: unknown, max: number, pattern = /^[\x20-\x7e]+$/): asserts v is string { requireThat(typeof v === 'string' && v.length <= max && pattern.test(v)); }
function bool(v: unknown): void { requireThat(typeof v === 'boolean'); }
function decimal(v: unknown, positive = false): void { text(v, 20, /^(0|[1-9][0-9]{0,19})$/); requireThat(BigInt(v) <= 0xffffffffffffffffn && (!positive || BigInt(v) > 0n)); }
function nullableInt(v: unknown, lo: number, hi = 0xffffffff): void { if (v !== null) integer(v, lo, hi); }
// A small bounded JSON decoder, not a router/framework: rejects duplicate decoded keys
// before JSON.parse could erase them, invalid UTF-8, NUL and excessive nesting.
export function decodeJson(raw: Uint8Array): JsonObject {
  requireThat(raw.byteLength > 0 && raw.byteLength <= 8192, 413, 'body_size');
  let s: string;
  try { s = new TextDecoder('utf-8', { fatal: true }).decode(raw); } catch { throw new ProtocolError(400, 'invalid_utf8'); }
  let i = 0;
  const ws = () => { while (/[ \t\r\n]/.test(s[i] ?? '') && i < s.length) i++; };
  const string = (): string => {
    const start = i++; requireThat(s[start] === '"');
    while (i < s.length) { const c = s[i++]; if (c === '\\') i++; else if (c === '"') {
      let value: string; try { value = JSON.parse(s.slice(start, i)) as string; } catch { throw new ProtocolError(400, 'invalid_json'); }
      requireThat(!value.includes('\0')); return value;
    } }
    throw new ProtocolError(400, 'invalid_json');
  };
  const value = (depth: number): unknown => {
    requireThat(depth <= 8); ws(); const c = s[i];
    if (c === '"') return string();
    if (c === '{') { i++; ws(); const o: JsonObject = Object.create(null) as JsonObject; if (s[i] === '}') { i++; return o; }
      while (true) { ws(); const k = string(); requireThat(!Object.hasOwn(o, k)); ws(); requireThat(s[i++] === ':'); o[k] = value(depth + 1); ws(); const end = s[i++]; if (end === '}') return o; requireThat(end === ','); }
    }
    if (c === '[') { i++; ws(); const a: unknown[] = []; if (s[i] === ']') { i++; return a; } while (true) { a.push(value(depth + 1)); ws(); const end = s[i++]; if (end === ']') return a; requireThat(end === ','); } }
    const token = /^(?:true|false|null|-?(?:0|[1-9][0-9]*)(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?)/.exec(s.slice(i))?.[0];
    requireThat(token); i += token.length; const v: unknown = JSON.parse(token); requireThat(typeof v !== 'number' || Number.isFinite(v)); return v;
  };
  const result = object(value(0)); ws(); requireThat(i === s.length); return result;
}
export interface Principal { deviceId: string; siteId: string; model: string; hwRev: string; protocol?: 0 | 1 }
export function validatePrincipal(p: Principal): void { text(p.deviceId, 64, IDENT); text(p.siteId, 32, /^[A-Za-z0-9-]+$/); text(p.model, 48, IDENT); text(p.hwRev, 32, IDENT); requireThat(p.protocol === undefined || p.protocol === 0 || p.protocol === 1); }
export interface SessionCommon { version: 1; deviceId: string; bootId: string; generation: number; sessionNonce: string; requestId: string }
export interface Hello extends SessionCommon { type: 'DEVICE_HELLO'; model: string; hwRev: string; firmwareVersion: string; capabilities: string[] }
export interface Adh { online: boolean; qualified: boolean; busy: boolean; firmwareVersion: number; modelCode: number; capability: number }
export interface Telemetry {
 transport: 'wifi'|'ethernet'|'cellular'|'none'; rssiDbm: number|null; uptimeMs: string; resetReason: number; freeHeapBytes: number;
 events: {durable:number;staged:number;storageError:number}|null; adh: Adh;
 cellular: {state:number;simReady:boolean;registered:boolean;attached:boolean;rssiRaw:number|null;rssiDbm:number|null;rssiCached:true;pdpState:'unknown'|'inactive'|'active_without_address'|'ready';pdpContextCount:number;activeCid:number|null;ipv4:string|null;ipv6:string|null};
 operation: {last:{row:number;column:number;result:'accepted'|'not_sent'|'unknown'|'busy'|'rejected';uptimeMs:string}|null;unknownCountBoot:number};
 ota: {enabled:boolean;phase:string;lastResult:number;lastCheckMs:string;runningRelease:number|null}; diagnostics: {networkState:number;cellularTlsCapable:boolean};
}
export interface Report extends SessionCommon {type:'DEVICE_SESSION_REPORT';sessionId:string;adh:Adh;status:Telemetry}
export interface DeviceEvent {version:1;type:'DEVICE_EVENT';sessionId:string;generation:number;id:string;sequence:string;uptimeMs:string;eventType:number;encoding:'hex';payload:string}
export interface ManifestRequest {schema:1;session_id:string;target:string;release_counter:number;version:string}
export interface Command {id:string;siteId:string;mappingVersion:'E100';holdMs:200;row:number;column:number;expiresAt:string}
export type Outcome = 'accepted'|'not_sent'|'unknown';
export function common(b: JsonObject, kind: string): void { requireThat(b.version === 1 && b.type === kind); text(b.deviceId,64,IDENT); text(b.bootId,32,/^[0-9a-f]{32}$/); integer(b.generation,1); text(b.sessionNonce,32,/^[0-9a-f]{32}$/); text(b.requestId,32,/^[0-9a-f]{32}$/); }
export function hello(b: JsonObject): Hello { common(b,'DEVICE_HELLO'); text(b.model,48,IDENT); text(b.hwRev,32,IDENT); text(b.firmwareVersion,64); requireThat(Array.isArray(b.capabilities) && b.capabilities.length <= 16); b.capabilities.forEach(c=>text(c,32,IDENT)); return b as unknown as Hello; }
function adh(v: unknown): void { const b=object(v); for(const k of ['online','qualified','busy']) bool(b[k]); for(const k of ['firmwareVersion','modelCode','capability']) integer(b[k],0,65535); }
export function report(b: JsonObject): Report {
 common(b,'DEVICE_SESSION_REPORT'); text(b.sessionId,64,IDENT); adh(b.adh); const s=object(b.status); requireThat(['wifi','ethernet','cellular','none'].includes(s.transport as string)); nullableInt(s.rssiDbm,-200,0); decimal(s.uptimeMs); integer(s.resetReason); integer(s.freeHeapBytes); adh(s.adh);
 const a=object(b.adh), sa=object(s.adh); requireThat(['online','qualified','busy','firmwareVersion','modelCode','capability'].every(k=>a[k]===sa[k]));
 if(s.events!==null){const e=object(s.events);integer(e.durable);integer(e.staged);integer(e.storageError,-2147483648,2147483647);}
 const c=object(s.cellular);integer(c.state);for(const k of ['simReady','registered','attached'])bool(c[k]);nullableInt(c.rssiRaw,0,31);nullableInt(c.rssiDbm,-200,0);requireThat(c.rssiCached===true);
 requireThat(['unknown','inactive','active_without_address','ready'].includes(c.pdpState as string));integer(c.pdpContextCount,0,16);nullableInt(c.activeCid,0,15);for(const [k,family] of [['ipv4',4],['ipv6',6]] as const){if(c[k]!==null){text(c[k],63);requireThat(isIP(c[k] as string)===family);}}requireThat(c.pdpState==='ready' ? c.activeCid!==null&&(c.ipv4!==null||c.ipv6!==null) : c.activeCid===null&&c.ipv4===null&&c.ipv6===null);
 const op=object(s.operation);integer(op.unknownCountBoot);if(op.last!==null){const l=object(op.last);integer(l.row);integer(l.column);requireThat(['accepted','not_sent','unknown','busy','rejected'].includes(l.result as string));decimal(l.uptimeMs);}
 const ota=object(s.ota);bool(ota.enabled);text(ota.phase,64,IDENT);integer(ota.lastResult,-2147483648,2147483647);decimal(ota.lastCheckMs);nullableInt(ota.runningRelease,1);
 const d=object(s.diagnostics);integer(d.networkState);bool(d.cellularTlsCapable);return b as unknown as Report;
}
export function event(b: JsonObject): DeviceEvent {requireThat(b.version===1&&b.type==='DEVICE_EVENT');text(b.sessionId,64,IDENT);integer(b.generation,1);text(b.id,49,/^[0-9a-f]{32}-[0-9a-f]{16}$/);decimal(b.sequence,true);requireThat(BigInt('0x'+b.id.slice(-16))===BigInt(b.sequence as string));decimal(b.uptimeMs);integer(b.eventType,1,65535);requireThat(b.encoding==='hex');text(b.payload,512,/^(?:[0-9a-f]{2})*$/);return b as unknown as DeviceEvent;}
export function manifestRequest(b: JsonObject): ManifestRequest {keys(b,['schema','session_id','target','release_counter','version']);requireThat(b.schema===1);text(b.session_id,64,IDENT);text(b.target,47);integer(b.release_counter,1);text(b.version,64);return b as unknown as ManifestRequest;}
export function command(c: Command): number {text(c.id,36,UUID);text(c.siteId,32,/^[A-Za-z0-9-]+$/);requireThat(c.mappingVersion==='E100'&&c.holdMs===200);integer(c.row,1,10);integer(c.column,1,4);text(c.expiresAt,24,/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z$/);const n=Date.parse(c.expiresAt);requireThat(Number.isFinite(n)&&n>=Date.UTC(2025,0,1)&&new Date(n).toISOString()===c.expiresAt);return n;}
