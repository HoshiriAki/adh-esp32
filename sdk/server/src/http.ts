import type { IncomingMessage, ServerResponse } from 'node:http';
import { DeviceServer } from './server.js';
/** Minimal adapter for an existing Node HTTP(S) server. TLS / trusted proxy,
 * connection/rate limits and request timeout policy remain host responsibilities.
 * Do not attach to untrusted plaintext HTTP in production. */
export function nodeHandler(sdk:Pick<DeviceServer,'handle'>):(req:IncomingMessage,res:ServerResponse)=>Promise<void>{
 return async(req,res)=>{
  const fail=(status:number,code:string)=>{res.writeHead(status,{'content-type':'application/json','connection':'close'});res.end(JSON.stringify({error:code}));};
  const all=(name:string)=>req.rawHeaders.filter((_,i)=>i%2===0&&req.rawHeaders[i]!.toLowerCase()===name).length;
  if(all('authorization')!==1){fail(401,'unauthorized');return;}
  if(req.headers['transfer-encoding']!==undefined||all('content-length')>1||all('content-type')>1){fail(400,'invalid_headers');return;}
  const length=req.headers['content-length'];
  if(req.method==='POST'&&(!length||!/^\d{1,5}$/.test(length))){fail(411,'length_required');return;}
  if(length&&Number(length)>8192){fail(413,'body_size');return;}
  let bytes=0;const chunks:Buffer[]=[];
  try{for await(const chunk of req){const b=Buffer.isBuffer(chunk)?chunk:Buffer.from(chunk as string);bytes+=b.length;if(bytes>8192){fail(413,'body_size');return;}chunks.push(b);}}
  catch{if(!res.destroyed)fail(400,'incomplete_body');return;}
  if(length&&bytes!==Number(length)){fail(400,'incomplete_body');return;}
  const result=await sdk.handle({method:req.method??'',path:req.url??'',authorization:req.headers.authorization,contentType:req.headers['content-type']??'',body:Buffer.concat(chunks)});
  if(!res.destroyed){res.writeHead(result.status,{...result.headers,'content-length':String(result.body.byteLength)});res.end(result.body);}
 };
}
