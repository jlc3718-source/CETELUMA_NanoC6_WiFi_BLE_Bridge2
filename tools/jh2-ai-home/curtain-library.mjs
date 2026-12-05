// Reconstructed from the GitHub schema audit and the existing recovered library.
// This is a bounded, authenticated library browser, not an external scraping job.
import {decodeGif40,closeLoop} from './ai_home_autonomous.mjs';
import {createHash} from 'node:crypto';
const fail=(status,message)=>Object.assign(Error(message),{status});
const sources=new Set(['all','internet','funimada','factory','imported']);
const listQuery=(db,source,query,offset,limit)=>{
 const f="(EXISTS(SELECT 1 FROM curtain_funimada_optimization f WHERE f.id=a.id) OR lower(a.source) LIKE '%funimada%')";
 const filter=source==='internet'?' AND NOT '+f:source==='funimada'?' AND '+f:'';
 const visible="a.parent_sequence IS NULL AND a.id NOT IN(SELECT id FROM curtain_internet_hidden_gallery) AND a.id NOT IN(SELECT id FROM curtain_internet_to_import WHERE state='pending')";
 const search='%'+query.toLowerCase().replace(/[\\%_]/g,'\\$&')+'%';
 const sql=[];
 const args=[];
 if(['all','internet','funimada'].includes(source)){
   sql.push("SELECT a.id,a.name,a.category,coalesce(t.holiday,a.holiday) holiday,a.source,a.kind,a.frame_count,a.sha256,CASE WHEN "+f+" THEN 'funimada' ELSE 'internet' END library FROM curtain_internet_art a LEFT JOIN curtain_internet_tags t ON t.id=a.id WHERE "+visible+filter+" AND lower(coalesce(a.name,'')||' '||coalesce(a.original_filename,'')||' '||coalesce(t.holiday,a.holiday,'')||' '||coalesce(a.category,'')) LIKE ? ESCAPE '\\'");
   args.push(search);
 }
 if(['all','factory'].includes(source)){
   sql.push("SELECT 'factory-'||g.effect_id id,'SmartDawn E-'||g.effect_id name,coalesce(e.effect_type,'Scene') category,'' holiday,g.source,'gif' kind,g.frame_count,g.sha256,'factory' library FROM curtain_factory_gifs g LEFT JOIN curtain_factory_examples e ON e.effect_id=g.effect_id WHERE g.effect_id BETWEEN 0 AND 50 AND lower('SmartDawn E-'||g.effect_id) LIKE ? ESCAPE '\\'");
   args.push(search);
 }
 if(['all','imported'].includes(source)){
   sql.push("SELECT id,name,'Imported artwork' category,theme holiday,source_url source,'gif' kind,2 frame_count,'' sha256,'imported' library FROM ai_home_imported_art WHERE lower(name||' '||theme) LIKE ? ESCAPE '\\'");
   args.push(search);
 }
 const base=sql.join(' UNION ALL ');
 return {total:db.prepare('SELECT count(*) n FROM ('+base+')').get(...args).n,items:db.prepare('SELECT * FROM ('+base+') ORDER BY name COLLATE NOCASE,id LIMIT ? OFFSET ?').all(...args,limit,offset)};
};
export function createCurtainLibrary({db,relay,enabled=()=>false}){
 db.exec("CREATE TABLE IF NOT EXISTS ai_home_imported_art (id TEXT PRIMARY KEY,name TEXT NOT NULL,source_url TEXT NOT NULL,license TEXT NOT NULL,author TEXT NOT NULL,gif BLOB NOT NULL,theme TEXT NOT NULL,created_at INTEGER NOT NULL)");
 function get(id,library){
  if(typeof id!=='string'||id.length>160||!id)return null;
  if(library==='factory'){
   const m=/^factory-(\d+)$/.exec(id);if(!m||Number(m[1])>50)return null;
   return db.prepare("SELECT 'SmartDawn E-'||effect_id name,gif bytes,'gif' kind,effect_id FROM curtain_factory_gifs WHERE effect_id=?").get(Number(m[1]));
  }
  if(library==='imported')return db.prepare("SELECT name,gif bytes,'gif' kind FROM ai_home_imported_art WHERE id=?").get(id);
  if(!['internet','funimada'].includes(library))return null;
  return db.prepare("SELECT name,gif bytes,kind FROM curtain_internet_art WHERE id=? AND parent_sequence IS NULL AND id NOT IN(SELECT id FROM curtain_internet_hidden_gallery) AND id NOT IN(SELECT id FROM curtain_internet_to_import WHERE state='pending')").get(id);
 }
 function list(params){
  const source=params.get('source')||'all';if(!sources.has(source))throw fail(400,'Unknown animation library');
  const q=String(params.get('q')||'').slice(0,120),offset=Math.max(0,Math.min(10000,Math.floor(Number(params.get('offset'))||0))),limit=Math.max(1,Math.min(48,Math.floor(Number(params.get('limit'))||24)));
  return {ok:true,source,offset,limit,...listQuery(db,source,q,offset,limit)};
 }
 function preview(id,library){
  const row=get(id,library);if(!row?.bytes)throw fail(404,'Animation not available');
  const bytes=Buffer.from(row.bytes);
  if(bytes.length>12*1024*1024)throw fail(413,'Preview exceeds limit');
  let mime;if(/^GIF8[79]a$/.test(bytes.toString('ascii',0,6)))mime='image/gif';
  else if(bytes.subarray(0,8).equals(Buffer.from([137,80,78,71,13,10,26,10])))mime='image/png';
  else if(bytes.toString('ascii',0,4)==='RIFF'&&bytes.toString('ascii',8,12)==='WEBP')mime='image/webp';
  else throw fail(415,'Unsupported preview format');
  return {bytes,mime};
 }
 function play(body){
  if(enabled())throw fail(409,'Disable AI Home before selecting manual artwork');
  if(relay.masterOffActive?.())throw fail(409,'Master OFF hold is active');
  const row=get(body?.id,body?.library);if(!row)throw fail(404,'Animation not found');
  if(body.library==='factory'){
   const command=relay.enqueue('effect',{id:row.effect_id});
   return {ok:true,commandId:command.id,state:command.state};
  }
  if(!row.bytes)throw fail(422,'Animation bytes unavailable');
  let decoded;try{decoded=decodeGif40(row.bytes,10)}catch(e){throw fail(422,'This item is not a playable animated GIF: '+e.message)}
  const asset=relay.upload({...closeLoop([decoded]),name:row.name});
  const command=relay.enqueue('asset',{sha256:asset.sha256});
  return {ok:true,commandId:command.id,state:command.state,sha256:asset.sha256};
 }
 return {list,preview,play};
}
