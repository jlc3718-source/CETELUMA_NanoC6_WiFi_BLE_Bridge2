import {createHash} from 'node:crypto';
import {deflateSync} from 'node:zlib';
import {readFileSync} from 'node:fs';
import {request as httpRequest} from 'node:http';
import {decodeGif40} from './ai_home_autonomous.mjs';
import {encode40PNG} from './local_ai.mjs';

const MODEL='moondream',CANDIDATE='qwen3-vl:2b',GEMMA='gemma4:12b';
export function visionModel(){try{const x=JSON.parse(readFileSync('/app/ai_home_vision_model.json','utf8'));if([CANDIDATE,GEMMA].includes(x.model)&&x.qualified===true)return x.model}catch{}return MODEL}
export const preferredPlanningModel=()=>visionModel()===GEMMA?GEMMA:'qwen2.5:1.5b-instruct';
let inferenceChain=Promise.resolve();
export function gemmaInference(task){
 const run=inferenceChain.then(task);
 inferenceChain=run.catch(()=>{});return run;
}
// Node fetch imposes a 300-second response-header timeout even when an
// AbortSignal permits more time. Use a local-only HTTP transport with an
// explicit end-to-end deadline instead. Stream tokens so the server can
// report progress and aggregate its native response for existing adapters.
function nativeGemma(url,body){
 if(url.protocol!=='http:'||!['127.0.0.1','localhost'].includes(url.hostname)||url.port!=='11434')throw Error('Gemma endpoint must be local Ollama');
 return new Promise((resolve,reject)=>{
  const payload=JSON.stringify({...body,stream:true});
  const abort=AbortSignal.timeout(40*60*1000);
  const req=httpRequest(url,{method:'POST',headers:{'Content-Type':'application/json','Content-Length':Buffer.byteLength(payload)},signal:abort},res=>{
   let line='',error='',content='',thinking='',last={},done=false;
   res.setEncoding('utf8');
   const consume=x=>{if(!x.trim())return;const j=JSON.parse(x);if(j.error)throw Error(j.error);content+=j.message?.content||j.response||'';thinking+=j.message?.thinking||j.thinking||'';last=j;if(j.done)done=true;};
   res.on('data',chunk=>{try{if(res.statusCode<200||res.statusCode>=300){error+=chunk;if(error.length>65536)req.destroy(Error('Oversized Ollama error'));return;}line+=chunk;let i;while((i=line.indexOf('\n'))>=0){consume(line.slice(0,i));line=line.slice(i+1);}if(line.length>1048576||content.length+thinking.length>2097152)throw Error('Oversized Ollama response');}catch(e){req.destroy(e);reject(e);}});
   res.on('error',reject);
   res.on('end',()=>{try{if(res.statusCode<200||res.statusCode>=300){resolve(new Response(error,{status:res.statusCode,headers:{'content-type':'application/json'}}));return;}consume(line);if(!done)throw Error('Incomplete Ollama inference stream');resolve(new Response(JSON.stringify({...last,response:content,message:{role:'assistant',content,thinking}}),{status:200,headers:{'content-type':'application/json'}}));}catch(e){reject(e);}});
  });
  req.on('error',reject);
  req.end(payload);
 });
}
export async function gemmaRequest(input,init={}){
 const u=new URL(typeof input==='string'?input:input.url||String(input));
 if(!/\/(?:api\/chat|api\/generate|v1\/chat\/completions)$/.test(u.pathname)||!init.body)return fetch(input,init);
 let body;try{body=JSON.parse(init.body)}catch{return fetch(input,init)}
 if(body.model!==GEMMA)return fetch(input,init);
 return gemmaInference(async()=>{
  const chat=u.pathname.endsWith('/v1/chat/completions');
  const planning=chat&&Array.isArray(body.messages)&&body.messages.some(m=>m.role==='system'&&String(m.content).includes('nightly show director'));
  const opts={...body.options,num_ctx:2048,draft_num_predict:0,num_batch:128,num_thread:2,num_predict:chat?(planning?1024:Math.min(1200,Math.max(512,Number(body.max_tokens||body.max_completion_tokens||body.options?.num_predict)||800))):Math.min(512,Number(body.options?.num_predict)||400)};
  if(chat){
   u.pathname='/api/chat';
   const format=body.response_format?.json_schema?.schema||(body.response_format?.type==='json_object'?'json':undefined);
   const native={model:GEMMA,messages:body.messages,format,think:planning,keep_alive:0,options:{...opts,temperature:body.temperature??0.2}};
   let res=await nativeGemma(u,native);
   if(!res.ok)return res;
   let x=await res.json();
   // A thinking budget can exhaust the context before emitting JSON.
   // Retry once with direct structured decoding rather than publishing an
   // invalid or incomplete plan. Normal plan validation remains mandatory.
   if(planning&&!x.message?.content?.trim()){res=await nativeGemma(u,{...native,think:false});if(!res.ok)return res;x=await res.json();}
   return new Response(JSON.stringify({model:GEMMA,choices:[{message:{role:'assistant',content:x.message?.content||''},finish_reason:'stop'}],usage:{prompt_tokens:x.prompt_eval_count||0,completion_tokens:x.eval_count||0}}),{status:200,headers:{'content-type':'application/json'}});
  }
  return nativeGemma(u,{...body,think:false,keep_alive:0,options:opts});
 });
}
const ANALYSIS_VERSION=3;
const SHA=/^[a-f0-9]{64}$/;
const clean=(v,n=120)=>String(v??'').replace(/[\u0000-\u001f\u007f]/g,' ').trim().slice(0,n);
const hash=x=>createHash('sha256').update(x).digest('hex');
const fail=(message,status=400)=>Object.assign(Error(message),{status});
const HOLIDAYS=[
 ['Veterans Day',/\b(?:veterans?['’]?\s+day|thank\s+(?:you\s+)?veterans?|pow\s*[\/-]?\s*mia)\b/i],
 ['Memorial Day',/\bmemorial\s+day\b/i],
 ['Independence Day',/\b(?:independence\s+day|fourth\s+of\s+july|4th\s+of\s+july)\b/i],
 ['Labor Day',/\blabou?r\s+day\b/i],
 ['Mother’s Day',/\bmothers?['’]?\s+day\b/i],
 ['Father’s Day',/\bfathers?['’]?\s+day\b/i],
 ['Earth Day',/\bearth\s+day\b/i],
 ['Juneteenth',/\bjuneteenth\b/i],
 ['Hanukkah',/\b(?:hanukkah|chanukah|menorah)\b/i],
 ['Kwanzaa',/\bkwanzaa\b/i],
 ['Christmas',/\b(?:christmas|santa claus|santa hat|reindeer|christmas tree|candy cane|snowman|christmas wreath)\b/i],
 ['Halloween',/\b(?:halloween|jack.o.lantern|ghost|witch|skeleton|pumpkin lantern)\b/i],
 ['Valentine',/\b(?:valentine|heart shape|hearts|romantic heart)\b/i],
 ['Breast Cancer Awareness',/\b(?:pink ribbon|breast cancer)\b/i],
 ['St. Patrick',/\b(?:shamrocks?|leprechauns?|st\.?\s*patrick(?:['’]s)?|saint patrick|four.leaf clovers?|pots? of gold)\b/i],
 ['Easter',/\b(?:easter|easter egg|easter bunny)\b/i],
 ['Thanksgiving',/\b(?:thanksgiving|turkey bird|cornucopia)\b/i],
 ['Patriotic',/\b(?:american flag|united states flag|stars and stripes)\b/i],
 ['New Year',/\b(?:new year|fireworks|champagne)\b/i]
];
const normalize=x=>clean(x,500).replace(/[_-]+/g,' ').replace(/\s+/g,' ').trim();
const SUBJECTS=[
 ['POW/MIA Flag',/\bpow\s*[\/-]?\s*mia\b/i],
 ['Thank You Veterans',/\bthank\s+(?:you\s+)?veterans?\b/i],
 ['Pot of gold',/\b(?:pots?\s+(?:of\s+)?gold|gold(?:en)?\s+(?:pot|cauldron)|cauldron\s+of\s+gold)\b/i],
 ['Shamrock',/\b(?:shamrocks?|clovers?)\b/i],
 ['Leprechaun',/\bleprechauns?\b/i],
 ['Christmas tree',/\bchristmas trees?\b/i],
 ['Santa Claus',/\b(?:santa claus|santa)\b/i],
 ['Reindeer',/\breindeer\b/i],['Snowman',/\bsnowm[ae]n\b/i],
 ['Candy cane',/\bcandy canes?\b/i],['Christmas wreath',/\bchristmas wreaths?\b/i],
 ['Jack-o’-lantern',/\b(?:jack.o.lantern|pumpkins?)\b/i],['Ghost',/\bghosts?\b/i],
 ['Pink ribbon',/\bpink ribbons?\b/i],['Heart',/\b(?:hearts?|heart shape)\b/i],
 ['Easter bunny',/\b(?:easter bunny|rabbit)\b/i],['Easter egg',/\beaster eggs?\b/i],
 ['Turkey',/\b(?:turkey|cornucopia)\b/i],['American flag',/\b(?:american flag|stars and stripes)\b/i],
 ['Fireworks',/\bfireworks?\b/i]
];
const holidayOf=x=>HOLIDAYS.find(([,r])=>r.test(normalize(x)))?.[0]||'Unclassified';
const subjectOf=x=>SUBJECTS.find(([,r])=>r.test(normalize(x)))?.[0]||null;
const invalidCaption=x=>!x||/^\s*[\[\(\{]?\s*[-\d.,\s]+\s*[\]\)\}]?\s*$/.test(x)||/^\s*(?:unknown|unidentified|none|unclear|n\/a)\s*\.?\s*$/i.test(x);
export function interpretCaption(caption){
 const raw=clean(caption,500),valid=!invalidCaption(raw),subject=valid?subjectOf(raw):null;
 const holiday=valid?holidayOf(raw):'Unclassified';
 const uncertain=!valid||/\b(?:possibly|might|unclear|not sure|appears to be|could be|cannot|abstract)\b/i.test(raw);
 let label=subject;
 if(!label&&valid){const short=raw.replace(/^(?:the image (?:shows|depicts)|this is|there is|a picture of)\s+/i,'').split(/[.;\n]/)[0].trim();if(short.split(/\s+/).length<=7&&short.length<=58)label=short;}
 return {label:label||'Unidentified animation',holiday,description:valid?raw:'Visual model returned no usable object label.',confidence:holiday!=='Unclassified'&&subject&&!uncertain?'high':uncertain?'low':'medium',visualValid:valid};
}
// Catalog title segments use "holiday · subject · original filename".
// A semantic subject is evidence, not something the vision model must guess.
function titleSubject(item,holiday){
 const raw=clean(item.name,500);
 const parts=raw.split(/\s*[·|]\s*/).map(normalize).filter(Boolean);
 const isGeneric=x=>!x||/^(?:smartdawn\s+e\s*\d+|unknown|unidentified|none|unclear|n\/a|untitled|animation|animated|gif|image|effect|art|miscellaneous|other|unclassified|internet art|funimada)$/i.test(x)||/^\d+(?:\s+\d+)*$/.test(x)||/^\d{4}\b/.test(x)||/\b(?:animated\s+gif|gif)\s+\d+$/i.test(x);
 const useful=x=>{const t=normalize(x).replace(/^(?:animated|animation)\s+/i,'').replace(/\s+(?:animated|animation|gif)(?:\s+\d+)?$/i,'').trim();return !isGeneric(t)&&t.length<=90&&t.split(/\s+/).length<=10?t:null;};
 const explicit=useful(item.subject);
 if(explicit&&holidayOf(explicit)!==explicit)return explicit;
 if(parts.length>=2){
   const firstHoliday=holidayOf(parts[0]);
   const candidates=parts.slice(firstHoliday!=='Unclassified'?1:0);
   for(const part of candidates){const t=useful(part);if(t&&holidayOf(t)!==t)return t;}
 }
 return null;
}
export function classifyAnimation(item,visual={}){
 const name=normalize(item.name),metadata=[item.holiday,item.subject,item.category,item.tags,name].filter(Boolean).map(normalize).join(' ');
 const declared=normalize(item.holiday),explicit=holidayOf(declared);
 const firstTitle=clean(item.name,500).split(/\s*[·|]\s*/)[0];
 const titleHoliday=holidayOf(firstTitle);
 const metaHoliday=explicit!=='Unclassified'?explicit:declared&&!/^(?:unclassified|unknown|none|other|general|n\/a)$/i.test(declared)?declared:titleHoliday!=='Unclassified'?titleHoliday:holidayOf(metadata);
 const structured=titleSubject(item,metaHoliday);
 const knownSubject=subjectOf([item.subject,item.name,item.tags].filter(Boolean).join(' '));
 let metaSubject=knownSubject||structured;
 if(metaHoliday==='Veterans Day'&&structured&&/^thank\s+you$/i.test(structured))metaSubject='Thank You Veterans';
 if(metaHoliday==='Veterans Day'&&/^pow\s*[\/-]?\s*mia$/i.test(structured||''))metaSubject='POW/MIA Flag';
 const visualHoliday=visual.holiday||'Unclassified',visualSubject=visual.label&&visual.label!=='Unidentified animation'?visual.label:null;
 const authoritative=!!metaSubject&&metaHoliday!=='Unclassified';
 const conflict=metaHoliday!=='Unclassified'&&visualHoliday!=='Unclassified'&&metaHoliday!==visualHoliday&&visual.confidence==='high';
 const subjectConflict=!!(metaSubject&&visualSubject&&SUBJECTS.some(([n])=>n===visualSubject)&&metaSubject!==visualSubject&&visual.confidence==='high');
 const holiday=metaHoliday!=='Unclassified'?metaHoliday:visualHoliday;
 const label=metaSubject||visualSubject||'Unidentified animation';
 const automatic=!conflict&&!subjectConflict&&holiday!=='Unclassified'&&label!=='Unidentified animation'&&(authoritative||visual.confidence==='high');
 return {label,holiday,description:authoritative?label+' — '+holiday+' (catalog title/metadata).':visual.description||'',visualDescription:visual.description||'',confidence:conflict||subjectConflict?'low':automatic?'high':visual.confidence||'low',classification:conflict||subjectConflict?'conflicting evidence':authoritative?'Catalog title / metadata':metaHoliday!=='Unclassified'?'Catalog metadata + image':'Image recognition',metadataAuthoritative:authoritative,needsReview:!automatic,visualValid:visual.visualValid===true,analysisVersion:ANALYSIS_VERSION};
}
const COLORS=[['red',[255,0,0]],['orange',[255,128,0]],['yellow',[255,255,0]],['green',[0,255,0]],['cyan',[0,255,255]],['blue',[0,0,255]],['purple',[155,0,255]],['pink',[255,80,160]],['white',[255,255,255]]];
export function frameMetrics(frames){
 const counts=new Map();let lit=0,changes=0,total=0;const signatures=[];
 for(let n=0;n<frames.length;n++){
  const f=frames[n];let bits='';
  for(let i=0;i<f.length;i+=4){
   const rgb=[f[i],f[i+1],f[i+2]],max=Math.max(...rgb);
   if(max>45){lit++;const norm=rgb.map(v=>v*255/max);const c=COLORS.reduce((a,b)=>norm.reduce((s,v,j)=>s+(v-a[1][j])**2,0)<=norm.reduce((s,v,j)=>s+(v-b[1][j])**2,0)?a:b);counts.set(c[0],(counts.get(c[0])||0)+1)}
   if(n){if(Math.abs(f[i]-frames[n-1][i])+Math.abs(f[i+1]-frames[n-1][i+1])+Math.abs(f[i+2]-frames[n-1][i+2])>60)changes++;total++}
  }
  for(let y=0;y<8;y++)for(let x=0;x<8;x++){let sum=0;for(let dy=0;dy<5;dy++)for(let dx=0;dx<5;dx++){const j=((y*5+dy)*40+x*5+dx)*4;sum+=Math.max(f[j],f[j+1],f[j+2])}bits+=sum>25*60?'1':'0'}
  signatures.push(bits);
 }
 return {colors:[...counts.entries()].sort((a,b)=>b[1]-a[1]).filter(x=>x[1]>=lit*.05).slice(0,5).map(x=>x[0]),motion:total?changes/total>.3?'High motion':changes/total>.06?'Moderate motion':'Subtle motion':'Still',visualFingerprint:hash(signatures.join('|')),coverage:lit/(frames.length*1600)};
}
function png(w,h,rgb){
 const crc=b=>{let c=0xffffffff;for(const x of b){c^=x;for(let i=0;i<8;i++)c=(c>>>1)^((c&1)?0xedb88320:0)}return(c^0xffffffff)>>>0};
 const chunk=(type,b)=>{const t=Buffer.from(type),n=Buffer.alloc(4),c=Buffer.alloc(4);n.writeUInt32BE(b.length);c.writeUInt32BE(crc(Buffer.concat([t,b])));return Buffer.concat([n,t,b,c])};
 const head=Buffer.alloc(13);head.writeUInt32BE(w,0);head.writeUInt32BE(h,4);head[8]=8;head[9]=2;const rows=Buffer.alloc((w*3+1)*h);
 for(let y=0;y<h;y++)rgb.copy(rows,y*(w*3+1)+1,y*w*3,(y+1)*w*3);
 return Buffer.concat([Buffer.from([137,80,78,71,13,10,26,10]),chunk('IHDR',head),chunk('IDAT',deflateSync(rows)),chunk('IEND',Buffer.alloc(0))]);
}
export function contactSheet(frames){
 // Four actual frames, enlarged by nearest-neighbor scaling, not invented imagery.
 const w=328,h=328,rgb=Buffer.alloc(w*h*3);
 for(let i=0;i<4;i++){
  const f=frames[Math.floor(i*(frames.length-1)/3)],ox=(i%2)*164,oy=Math.floor(i/2)*164;
  for(let y=0;y<160;y++)for(let x=0;x<160;x++){const j=(Math.floor(y/4)*40+Math.floor(x/4))*4,k=((oy+y)*w+ox+x)*3;rgb[k]=f[j];rgb[k+1]=f[j+1];rgb[k+2]=f[j+2]}
 }
 return png(w,h,rgb);
}
export function singleFrameImage(frames){
 // Pick the frame with the most visible pixels, enlarge without smoothing.
 const weight=f=>{let n=0;for(let i=0;i<f.length;i+=4)if(Math.max(f[i],f[i+1],f[i+2])>45)n++;return n};
 const f=frames.reduce((best,x)=>weight(x)>weight(best)?x:best,frames[0]);
 const w=240,rgb=Buffer.alloc(w*w*3);
 for(let y=0;y<w;y++)for(let x=0;x<w;x++){const j=(Math.floor(y/6)*40+Math.floor(x/6))*4,k=(y*w+x)*3;rgb[k]=f[j];rgb[k+1]=f[j+1];rgb[k+2]=f[j+2]}
 return png(w,w,rgb);
}
export async function seeAnimation(image,item={},selected=visionModel()){
 const r=await (selected===GEMMA?gemmaRequest:fetch)('http://127.0.0.1:11434/api/generate',{method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify({model:selected,prompt:'What is the main recognizable object or pattern in this pixel art image? Answer with a short object name, maximum five words. Do not return bounding box coordinates. If unclear, say unknown.',images:[image.toString('base64')],stream:false,keep_alive:0,options:{temperature:0,num_predict:32,num_thread:2,num_ctx:2048}}),signal:AbortSignal.timeout(180000)});
 if(!r.ok)throw Error('Vision model HTTP '+r.status);const j=await r.json();return {...interpretCaption(j.response),visualModel:selected};
}
export function createVisionReview({db,clock=Date.now,infer=seeAnimation}){
 db.exec("CREATE TABLE IF NOT EXISTS ai_home_vision_v1 (sha TEXT PRIMARY KEY,asset_id TEXT NOT NULL,source TEXT NOT NULL,analysis TEXT NOT NULL,review TEXT NOT NULL DEFAULT 'pending',user_label TEXT,user_holiday TEXT,updated INTEGER NOT NULL)");
 let busy=false,next=0,lastError=null;const requested=new Set();
 function inventory(){
  const f=db.prepare("SELECT 'factory-'||effect_id id,sha256 sha,'SmartDawn' source, 'SmartDawn E-'||effect_id name FROM curtain_factory_gifs WHERE frame_count>1 AND effect_id BETWEEN 0 AND 50").all();
  const cols=new Set(db.prepare('PRAGMA table_info(curtain_internet_art)').all().map(c=>c.name));
  const tagCols=new Set(db.prepare('PRAGMA table_info(curtain_internet_tags)').all().map(c=>c.name));
  const fields=['holiday','subject','category','tags'].map(k=>tagCols.has(k)&&cols.has(k)?'coalesce(nullif(t.'+k+',\'\'),a.'+k+') '+k:tagCols.has(k)?'t.'+k:cols.has(k)?'a.'+k:'NULL '+k).join(',');
  const i=db.prepare("SELECT a.id,a.sha256 sha,CASE WHEN f.id IS NOT NULL OR lower(a.source||' '||a.name) LIKE '%funimada%' THEN 'Funimada' ELSE 'Internet Art' END source,a.name,"+fields+" FROM curtain_internet_art a LEFT JOIN curtain_funimada_optimization f ON f.id=a.id "+(tagCols.has('id')?'LEFT JOIN curtain_internet_tags t ON t.id=a.id ':'')+"WHERE a.kind='gif' AND a.frame_count>1 AND a.parent_sequence IS NULL AND a.id NOT IN (SELECT id FROM curtain_internet_hidden_gallery) AND a.id NOT IN (SELECT id FROM curtain_internet_to_import WHERE state='pending')").all();
  const a=db.prepare("SELECT name FROM sqlite_master WHERE type='table' AND name='ai_home_imported_art'").get()?db.prepare("SELECT id,name,gif FROM ai_home_imported_art LIMIT 200").all().map(x=>({id:x.id,name:x.name,source:'Internet Art',sha:hash(x.gif)})):[];
  return [...new Map([...f,...i,...a].filter(x=>SHA.test(x.sha||'')).map(x=>[x.sha,x])).values()];
 }
 const rowFor=sha=>db.prepare('SELECT * FROM ai_home_vision_v1 WHERE sha=?').get(sha);
 function refreshLegacy(all){
  const rows=db.prepare("SELECT sha,analysis,review FROM ai_home_vision_v1 WHERE review IN ('pending','auto')").all();
  const items=new Map(all.map(x=>[x.sha,x]));
  for(const row of rows){let a;try{a=JSON.parse(row.analysis)}catch{continue}
   if(a.analysisVersion===ANALYSIS_VERSION)continue;const item=items.get(row.sha);if(!item)continue;
   const revised=classifyAnimation(item,interpretCaption(a.visualDescription||a.description||a.label));
   db.prepare("UPDATE ai_home_vision_v1 SET analysis=?,review=?,updated=? WHERE sha=? AND review IN ('pending','auto')").run(JSON.stringify({...a,...revised,visualRecheck:!revised.metadataAuthoritative}),revised.needsReview?'pending':'auto',clock(),row.sha);
  }
 }
 function lookup(sha){
  const r=rowFor(sha);if(!r)return null;let a;try{a=JSON.parse(r.analysis)}catch{return null}
  return {...a,sha:r.sha,id:r.asset_id,source:r.source,review:r.review,label:r.user_label||a.label,holiday:r.user_holiday||a.holiday,confirmed:r.review==='confirmed'};
 }
 function bytesFor(x){
  if(x.id.startsWith('factory-'))return db.prepare('SELECT gif FROM curtain_factory_gifs WHERE effect_id=?').get(Number(x.id.slice(8)))?.gif;
  if(x.id.startsWith('ai-'))return db.prepare('SELECT gif FROM ai_home_imported_art WHERE id=?').get(x.id)?.gif;
  return db.prepare('SELECT gif FROM curtain_internet_art WHERE id=?').get(x.id)?.gif;
 }
 async function tick(){
  if(busy||clock()<next)return;busy=true;let item;
  try{
   const all=inventory();refreshLegacy(all);
   const rows=db.prepare('SELECT sha,review,analysis FROM ai_home_vision_v1').all(),done=new Set(rows.map(x=>x.sha));
   const redo=new Set(rows.filter(x=>{try{return ['pending','auto'].includes(x.review)&&(JSON.parse(x.analysis).visualRecheck===true||(!JSON.parse(x.analysis).metadataAuthoritative&&visionModel()!==MODEL&&JSON.parse(x.analysis).model!==visionModel()))}catch{return false}}).map(x=>x.sha));
   item=all.find(x=>requested.has(x.sha))||all.find(x=>redo.has(x.sha))||all.find(x=>!done.has(x.sha));if(!item)return;
   const bytes=bytesFor(item);if(!bytes||hash(bytes)!==item.sha)throw Error('Source asset changed');
   const a=decodeGif40(bytes,8),metrics=frameMetrics(a.frames);
   const catalogOnly=classifyAnimation(item);let visual={};try{if(!catalogOnly.metadataAuthoritative||requested.has(item.sha))visual=await infer(singleFrameImage(a.frames),item)}catch(e){visual={label:'Unidentified animation',holiday:'Unclassified',confidence:'low',description:'Visual recognition unavailable: '+clean(e.message,100)};}
   const result=classifyAnimation(item,visual);
   const previous=rowFor(item.sha);if(previous?.review==='confirmed'&&!requested.has(item.sha))return;
   const preview=a.frames.map(f=>'data:image/png;base64,'+encode40PNG(f).toString('base64'));
   const analysis={...result,...metrics,preview,delays:a.delays,model:visual.visualModel||(catalogOnly.metadataAuthoritative&&!requested.has(item.sha)?'catalog-metadata':visionModel()),originalName:item.name};
   db.prepare("INSERT INTO ai_home_vision_v1(sha,asset_id,source,analysis,review,updated) VALUES(?,?,?,?,?,?) ON CONFLICT(sha) DO UPDATE SET analysis=excluded.analysis,review=excluded.review,updated=excluded.updated WHERE ai_home_vision_v1.review NOT IN ('confirmed','rejected')").run(item.sha,item.id,item.source,JSON.stringify(analysis),result.needsReview?'pending':'auto',clock());
   requested.delete(item.sha);
   lastError=null;next=clock()+60000;
  }catch(e){
   lastError=clean(e.message,150);next=clock()+300000;
   // Corrupt or unsupported files must not permanently block the rest of the scan.
   if(item&&/GIF|raster|dictionary|dimensions|Source asset changed/i.test(lastError)){
     db.prepare("INSERT OR IGNORE INTO ai_home_vision_v1(sha,asset_id,source,analysis,review,updated) VALUES(?,?,?,?,?,?)").run(item.sha,item.id,item.source,JSON.stringify({label:'Unable to decode animation',holiday:'Unclassified',confidence:'low',description:lastError,originalName:item.name}), 'unreadable',clock());
   }
  }finally{busy=false}
 }
 function review(input){
  const sha=String(input?.sha||''),action=input?.action;if(!SHA.test(sha))throw fail('Invalid animation');
  const a=lookup(sha);if(!a)throw fail('Animation has not been analyzed',404);
  if(action==='reanalyze'){if(a.confirmed)throw fail('Confirmed labels are retained');requested.add(sha);next=0;return;}
  if(action==='reject'){db.prepare("UPDATE ai_home_vision_v1 SET review='rejected',updated=? WHERE sha=?").run(clock(),sha);return;}
  if(action==='confirm'||action==='correct'){
   const label=action==='correct'?clean(input.label):a.label,holiday=action==='correct'?clean(input.holiday,80):a.holiday;
   if(!label||!holiday)throw fail('Label and holiday are required');
   db.prepare("UPDATE ai_home_vision_v1 SET review='confirmed',user_label=?,user_holiday=?,updated=? WHERE sha=?").run(label,holiday,clock(),sha);return;
  }
  throw fail('Unsupported review action');
 }
 function status(){
  const all=inventory();refreshLegacy(all);const total=all.length,known=new Set(all.map(a=>a.sha)),rows=db.prepare("SELECT sha,review FROM ai_home_vision_v1 ORDER BY updated DESC").all().filter(x=>known.has(x.sha));
  const pending=rows.filter(x=>x.review==='pending');
  return {total,analyzed:rows.length,confirmed:rows.filter(x=>x.review==='confirmed').length,automatic:rows.filter(x=>x.review==='auto').length,pending:pending.length,busy,lastError,model:visionModel(),items:pending.slice(0,5).map(x=>({...lookup(x.sha),reanalyzing:requested.has(x.sha)}))};
 }
 return {tick,lookup,review,status};
}
