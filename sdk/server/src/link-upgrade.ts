import { createHash } from 'node:crypto';
import type { IncomingMessage } from 'node:http';
import type { Duplex } from 'node:stream';
import { TLSSocket } from 'node:tls';
import { DEVICE_LINK_MAX_BYTES, DEVICE_LINK_PATH, DEVICE_LINK_SUBPROTOCOL } from './link-wire.js';
import type { DeviceLinkV2, LinkConnection } from './link.js';

const WS_GUID='258EAFA5-E914-47DA-95CA-C5AB0DC85B11';
// OEM modem hex encoding can take over 8.5 s for 4096 bytes at 9600 baud.
const MAX_FRAGMENTS=16, MAX_PENDING=8, MAX_WRITES=32768, FRAME_MS=15000, MESSAGE_MS=25000;
const closeCodes=new Set([1000,1001,1002,1003,1007,1008,1009,1010,1011,1012,1013,1014]);
function frame(opcode:number,body:Buffer):Buffer {
 const n=body.byteLength;
 const out=Buffer.allocUnsafe((n<=125?2:4)+n);out[0]=128|opcode;
 if(n<=125)out[1]=n;else{out[1]=126;out.writeUInt16BE(n,2);}
 body.copy(out,n<=125?2:4);return out;
}
function reject(socket:Duplex,status:string,extra=''):void {
 socket.on('error',()=>socket.destroy());
 socket.end(`HTTP/1.1 ${status}\r\nConnection: close\r\nContent-Length: 0\r\n${extra}\r\n`);
}

/** A small RFC 6455 server profile: text only, no extensions, bounded fragments and buffers. */
class BoundedWebSocket {
 #connection?:LinkConnection;#closed=false;#processing=false;#queue:Buffer[]=[];
 #head=Buffer.alloc(8);#headLen=0;#headNeed=2;
 #opcode=-1;#fin=false;#left=0;#read=0;#maskAt=0;
 #text=Buffer.alloc(DEVICE_LINK_MAX_BYTES);#textLen=0;#fragments=0;
 #control=Buffer.alloc(125);
 #frameDeadline?:NodeJS.Timeout;#messageDeadline?:NodeJS.Timeout;
 constructor(readonly socket:Duplex){}
 start(connection:LinkConnection,head:Buffer):void{
  this.#connection=connection;
  this.socket.on('close',()=>this.#end());
  this.socket.on('error',()=>{this.#end();this.socket.destroy();});
  this.socket.on('end',()=>{this.#end();this.socket.destroy();});
  this.socket.on('data',(chunk:Buffer)=>this.#input(chunk));
  if(head.length)this.#input(head);
 }
 send(raw:Buffer):boolean{return this.#write(1,raw);}
 #write(opcode:number,body:Buffer):boolean {
  if(this.#closed||!this.socket.writable||this.socket.destroyed||this.socket.writableLength+body.length+4>MAX_WRITES)return false;
  // write(false) is the stream high-water mark, not a write error; hard cap above.
  this.socket.write(frame(opcode,body));return true;
 }
 #end():void {
  if(this.#closed)return;this.#closed=true;this.#queue=[];
  clearTimeout(this.#frameDeadline);clearTimeout(this.#messageDeadline);this.#connection?.ended();
 }
 close(code:number):void {
  const reason=Buffer.alloc(2);reason.writeUInt16BE(code);this.#closeFrame(reason);
 }
 #closeFrame(reason:Buffer):void {
  if(this.#closed)return;
  const sent=this.#write(8,reason);this.#end();
  if(!sent){this.socket.destroy();return;}
  const closeTimer=setTimeout(()=>this.socket.destroy(),1000).unref();
  this.socket.once('close',()=>clearTimeout(closeTimer));this.socket.end();
 }
 #input(chunk:Buffer):void {
  let i=0;
  while(!this.#closed&&i<chunk.length){
   if(this.#opcode<0){
    if(this.#headLen===0)this.#frameDeadline=setTimeout(()=>this.close(1008),FRAME_MS).unref();
    const n=Math.min(this.#headNeed-this.#headLen,chunk.length-i);
    chunk.copy(this.#head,this.#headLen,i,i+n);i+=n;this.#headLen+=n;
    if(this.#headLen!==this.#headNeed)continue;
    if(this.#headNeed===2){
     const first=this.#head[0]!,second=this.#head[1]!;
     const opcode=first&15;const short=second&127;
     if((first&112)!==0||(second&128)===0||![0,1,2,8,9,10].includes(opcode)){this.close(1002);return;}
     if(opcode>=8&&((first&128)===0||short>125)){this.close(1002);return;}
     if(opcode===2){this.close(1003);return;}
     if(short===127){this.close(1009);return;} // minimally encoded length must exceed 65535
     this.#headNeed=short===126?8:6;continue;
    }
    const opcode=this.#head[0]!&15;const short=this.#head[1]!&127;const length=short===126?this.#head.readUInt16BE(2):short;
    if(short===126&&length<126){this.close(1002);return;}
    if(opcode<=1){
     if((opcode===0)!==(this.#fragments>0)){this.close(1002);return;}
     if(length+this.#textLen>DEVICE_LINK_MAX_BYTES||++this.#fragments>MAX_FRAGMENTS){this.close(1009);return;}
     if(this.#fragments===1)this.#messageDeadline=setTimeout(()=>this.close(1008),MESSAGE_MS).unref();
    }
    this.#opcode=opcode;this.#fin=(this.#head[0]!&128)!==0;this.#left=length;this.#read=0;this.#maskAt=this.#headNeed-4;
    if(length===0)this.#finish();
   }else{
    const n=Math.min(chunk.length-i,this.#left-this.#read);
    const output=this.#opcode>=8?this.#control:this.#text;
    const offset=this.#opcode>=8?0:this.#textLen;
    for(let j=0;j<n;j++)output[offset+this.#read+j]=chunk[i+j]!^this.#head[this.#maskAt+((this.#read+j)&3)]!;
    i+=n;this.#read+=n;if(this.#read===this.#left)this.#finish();
   }
  }
 }
 #finish():void {
  const op=this.#opcode;
  clearTimeout(this.#frameDeadline);this.#opcode=-1;this.#headLen=0;this.#headNeed=2;
  if(op===8){
   const body=this.#control.subarray(0,this.#read);
   if(body.length===1){this.close(1002);return;}
   if(body.length>=2){
    const code=body.readUInt16BE(0);
    if(!closeCodes.has(code)&&(code<3000||code>4999)){this.close(1002);return;}
    try{new TextDecoder('utf-8',{fatal:true}).decode(body.subarray(2));}catch{this.close(1007);return;}
   }
   this.#closeFrame(body);return;
  }
  if(op===9){if(!this.#write(10,this.#control.subarray(0,this.#read)))this.close(1013);return;}
  if(op===10)return;
  this.#textLen+=this.#read;
  if(!this.#fin)return;
  clearTimeout(this.#messageDeadline);
  if(this.#queue.length>=MAX_PENDING){this.close(1013);return;}
  try{new TextDecoder('utf-8',{fatal:true}).decode(this.#text.subarray(0,this.#textLen));}catch{this.close(1007);return;}
  this.#queue.push(Buffer.from(this.#text.subarray(0,this.#textLen)));
  this.#fragments=0;this.#textLen=0;
  void this.#pump();
 }
 async #pump():Promise<void> {
  if(this.#processing)return;this.#processing=true;
  try{while(!this.#closed&&this.#queue.length)await this.#connection!.receive(this.#queue.shift()!);}
  catch{this.close(1011);}finally{this.#processing=false;}
 }
}

/** Mount as an `upgrade` listener on the actual HTTPS server. No forwarded TLS header is trusted. */
export function nodeDeviceLinkV2Upgrade(sdk:DeviceLinkV2):(req:IncomingMessage,socket:Duplex,head:Buffer)=>void {
 return (req,socket,head)=>{
  if(!(req.socket instanceof TLSSocket)||!req.socket.encrypted||socket!==req.socket){reject(socket,'403 Forbidden');return;}
  if(req.url!==DEVICE_LINK_PATH){reject(socket,'404 Not Found');return;}
  if(req.method!=='GET'||req.httpVersion!=='1.1'){reject(socket,'400 Bad Request');return;}
  const count=(name:string)=>req.rawHeaders.filter((h,i)=>i%2===0&&h.toLowerCase()===name).length;
  for(const name of ['host','upgrade','connection','sec-websocket-key','sec-websocket-version','sec-websocket-protocol']){
   if(count(name)!==1){reject(socket,'400 Bad Request');return;}
  }
  if(req.headers['transfer-encoding']!==undefined||req.headers['content-length']!==undefined||
     req.headers.upgrade?.toLowerCase()!=='websocket'||!req.headers.connection?.split(',').some(v=>v.trim().toLowerCase()==='upgrade')){
   reject(socket,'400 Bad Request');return;
  }
  if(req.headers['sec-websocket-version']!=='13'){reject(socket,'426 Upgrade Required','Sec-WebSocket-Version: 13\r\n');return;}
  const key=req.headers['sec-websocket-key'];
  if(req.headers['sec-websocket-protocol']!==DEVICE_LINK_SUBPROTOCOL||typeof key!=='string'||!(/^[A-Za-z0-9+/]{22}==$/.test(key))||Buffer.from(key,'base64').toString('base64')!==key){
   reject(socket,'400 Bad Request');return;
  }
  const transport=new BoundedWebSocket(socket);const link=sdk.attachTransport(transport);
  if(!link){reject(socket,'503 Service Unavailable');return;}
  const accept=createHash('sha1').update(key+WS_GUID,'ascii').digest('base64');
  socket.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\nSec-WebSocket-Protocol: ${DEVICE_LINK_SUBPROTOCOL}\r\n\r\n`);
  transport.start(link,head);
 };
}
