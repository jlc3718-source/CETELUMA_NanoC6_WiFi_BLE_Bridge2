import {createHash} from 'node:crypto';
import {deflateSync} from 'node:zlib';
import {decodeGif40} from './ai_home_autonomous.mjs';
import {encode40PNG} from './local_ai.mjs';

const MODEL='moondream';
const SHA=/^[a-f0-9]{64}$/;
const clean=(v,n=120)=>String(v??'').replace(/[\u0000-\u001f\u007f]/g,' ').trim().slice(0,n);
const hash=x=>createHash('sha256').update(x).digest('hex');
const fail=(message,status=400)=>Object.assign(Error(message),{status});
const HOLIDAYS=[
 ['Christmas',/\b(?:christmas|santa claus|santa hat|reindeer|christmas tree|candy cane|snowman|christmas wreath)\b/i],
 ['Halloween',/\b(?:halloween|jack.o.lantern|ghost|witch|skeleton|pumpkin lantern)\b/i],
 ['Valentine',/\b(?:valentine|heart shape|hearts|romantic heart)\b/i],
 ['Breast Cancer Awareness',/\b(?:pink ribbon|breast cancer)\b/i],
 ['St. Patrick',/\b(?:shamrock|leprechaun|st\.? patrick)\b/i],
 ['Easter',/\b(?:easter|easter egg|easter bunny)\b/i],
 ['Thanksgiving',/\b(?:thanksgiving|turkey bird|cornucopia)\b/i],
 ['Patriotic',/\b(?:american flag|united states flag|stars and stripes)\b/i],
 ['New Year',/\b(?:new year|fireworks|champagne)\b/i]
];
export function interpretCaption(caption){
 const label=clean(caption,100),holiday=HOLIDAYS.find(([,r])=>r.test(caption))?.[0]||'Unclassified';
 const uncertain=/\b(?:possibly|might|unclear|not sure|appears to be|could be|cannot|abstract)\b/i.test(caption);
 return {label:label||'Unidentified animation',holiday,description:clean(caption,500),confidence:holiday!=='Unclassified'&&!uncertain?'high':uncertain?'low':'medium'};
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
export async function seeAnimation(sheet){
 const r=await fetch('http://127.0.0.1:11434/api/generate',{method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify({model:MODEL,prompt:'These four panels are sampled frames of ONE 40x40 LED pixel animation. Describe the actual recognizable object or pattern shown, visible motion, and any obvious holiday symbol. Do not invent a holiday if you cannot see one. Be concise.',images:[sheet.toString('base64')],stream:false,keep_alive:0,options:{temperature:0,num_predict:100,num_thread:2}}),signal:AbortSignal.timeout(480000)});
 if(!r.ok)throw Error('Vision model HTTP '+r.status);const j=await r.json();if(!j.response?.trim())throw Error('No visual description');return interpretCaption(j.response);
}
export function createVisionReview({db,clock=Date.now,infer=seeAnimation}){
 db.exec("CREATE TABLE IF NOT EXISTS ai_home_vision_v1 (sha TEXT PRIMARY KEY,asset_id TEXT NOT NULL,source TEXT NOT NULL,analysis TEXT NOT NULL,review TEXT NOT NULL DEFAULT 'pending',user_label TEXT,user_holiday TEXT,updated INTEGER NOT NULL)");
 let busy=false,next=0,lastError=null;const requested=new Set();
 function inventory(){
  const f=db.prepare("SELECT 'factory-'||effect_id id,sha256 sha,'SmartDawn' source, 'SmartDawn E-'||effect_id name FROM curtain_factory_gifs WHERE frame_count>1 AND effect_id BETWEEN 0 AND 50").all();
  const i=db.prepare("SELECT a.id,a.sha256 sha,CASE WHEN f.id IS NOT NULL OR lower(a.source||' '||a.name) LIKE '%funimada%' THEN 'Funimada' ELSE 'Internet Art' END source,a.name FROM curtain_internet_art a LEFT JOIN curtain_funimada_optimization f ON f.id=a.id WHERE a.kind='gif' AND a.frame_count>1 AND a.parent_sequence IS NULL AND a.id NOT IN (SELECT id FROM curtain_internet_hidden_gallery) AND a.id NOT IN (SELECT id FROM curtain_internet_to_import WHERE state='pending')").all();
  const a=db.prepare("SELECT name FROM sqlite_master WHERE type='table' AND name='ai_home_imported_art'").get()?db.prepare("SELECT id,name,gif FROM ai_home_imported_art LIMIT 200").all().map(x=>({id:x.id,name:x.name,source:'Internet Art',sha:hash(x.gif)})):[];
  return [...new Map([...f,...i,...a].filter(x=>SHA.test(x.sha||'')).map(x=>[x.sha,x])).values()];
 }
 const rowFor=sha=>db.prepare('SELECT * FROM ai_home_vision_v1 WHERE sha=?').get(sha);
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
   const all=inventory(),done=new Set(db.prepare('SELECT sha FROM ai_home_vision_v1').all().map(x=>x.sha));
   item=all.find(x=>requested.has(x.sha))||all.find(x=>!done.has(x.sha));if(!item)return;
   const bytes=bytesFor(item);if(!bytes||hash(bytes)!==item.sha)throw Error('Source asset changed');
   const a=decodeGif40(bytes,8),metrics=frameMetrics(a.frames);
   const result=await infer(contactSheet(a.frames));
   const previous=rowFor(item.sha);if(previous?.review==='confirmed'&&!requested.has(item.sha))return;
   const preview=a.frames.map(f=>'data:image/png;base64,'+encode40PNG(f).toString('base64'));
   const analysis={...result,...metrics,preview,delays:a.delays,model:MODEL,originalName:item.name};
   db.prepare("INSERT INTO ai_home_vision_v1(sha,asset_id,source,analysis,updated) VALUES(?,?,?,?,?) ON CONFLICT(sha) DO UPDATE SET analysis=excluded.analysis,updated=excluded.updated WHERE ai_home_vision_v1.review!='confirmed'").run(item.sha,item.id,item.source,JSON.stringify(analysis),clock());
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
  const all=inventory(),total=all.length,known=new Set(all.map(a=>a.sha)),rows=db.prepare("SELECT sha,review FROM ai_home_vision_v1 ORDER BY updated DESC").all().filter(x=>known.has(x.sha));
  const pending=rows.filter(x=>x.review==='pending');
  return {total,analyzed:rows.length,confirmed:rows.filter(x=>x.review==='confirmed').length,pending:pending.length,busy,lastError,model:MODEL,items:pending.slice(0,5).map(x=>({...lookup(x.sha),reanalyzing:requested.has(x.sha)}))};
 }
 return {tick,lookup,review,status};
}
