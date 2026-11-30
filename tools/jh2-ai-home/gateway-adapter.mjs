// Jason Home 2 adapter. The gateway's original scheduler remains the clock.
import {calendarObservances,scoreArtwork,decodeGif40,animateArt,closeLoop} from './ai_home_autonomous.mjs';
import {nightBounds,lightingNightDate,resolveNightCandidates} from './night_resolver.mjs';
import {encode40PNG} from './local_ai.mjs';
import {createHash} from 'node:crypto';
const dayKey=d=>[d.year,String(d.month).padStart(2,'0'),String(d.day).padStart(2,'0')].join('-');
const nextDay=d=>{const a=new Date(Date.UTC(d.year,d.month-1,d.day+1));return {year:a.getUTCFullYear(),month:a.getUTCMonth()+1,day:a.getUTCDate()}};
const plain=(x,n=160)=>String(x??'').replace(/<[^>]*>/g,' ').replace(/\s+/g,' ').trim().slice(0,n);
export function makeContexts({cfg,now,location,previous}){
  const c=structuredClone(cfg);
  c.settings={...c.settings,enabled:true,overlap:2};
  c.events=(c.events||[]).filter(e=>!/(?:^master$|test.halloween|^ai-once-)/i.test(String(e.id))).map(e=>({...e,enabled:true}));
  const date=lightingNightDate(c,now,location.lat,location.lon,location.tz);
  const days=[date];for(let i=1;i<30;i++)days.push(nextDay(days.at(-1)));return days.map(day=>{
    const bounds=nightBounds(c,day,location.lat,location.lon,location.tz);
    const observed=calendarObservances(day);
    const events=resolveNightCandidates(c,day,location.lat,location.lon,location.tz).filter(x=>x.id&&!/test|master/i.test(x.name)).map(x=>({id:x.id,name:plain(x.name,80),subject:plain(x.name,80),priority:50}));
    const candidates=[...observed,...events].sort((a,b)=>b.priority-a.priority);
    return {night:dayKey(day),start:bounds.start,end:bounds.schedule2End??bounds.end,candidates,brightness:Number(c.settings.brightness)||70,previous};
  });
}
function catalog(db){
  return db.prepare("SELECT a.id,a.name,a.kind,a.frame_count,a.category,a.source,a.license,coalesce(t.holiday,a.holiday) holiday,t.subject,t.tags FROM curtain_internet_art a LEFT JOIN curtain_internet_tags t ON t.id=a.id WHERE a.parent_sequence IS NULL AND a.kind='gif' AND a.frame_count>1 AND a.id NOT IN (SELECT id FROM curtain_internet_hidden_gallery) AND a.id NOT IN (SELECT id FROM curtain_internet_to_import WHERE state='pending')").all().map(a=>{let tags=[];try{tags=JSON.parse(a.tags||'[]')}catch{}return {...a,tags}});
}
const MAX_GIF=4*1024*1024;
async function getBounded(url,accept){
  const u=new URL(url);
  if(u.protocol!=='https:'||!['commons.wikimedia.org','upload.wikimedia.org'].includes(u.hostname)||u.username||u.password||u.port)throw Error('Unapproved artwork host');
  const r=await fetch(u,{redirect:'error',signal:AbortSignal.timeout(18000),headers:{'user-agent':'JasonHome2-AIHome/1.0 (personal LED display; Wikimedia Commons artwork)','accept':accept}});
  if(!r.ok)throw Error('Artwork source HTTP '+r.status);
  if(Number(r.headers.get('content-length')||0)>MAX_GIF)throw Error('Artwork response exceeds size limit');
  if(accept==='image/gif'&&!/^image\/gif(?:;|$)/i.test(r.headers.get('content-type')||''))throw Error('Artwork is not GIF');
  const chunks=[];let bytes=0;
  for await(const chunk of r.body){bytes+=chunk.length;if(bytes>MAX_GIF)throw Error('Artwork response exceeds size limit');chunks.push(Buffer.from(chunk))}
  return Buffer.concat(chunks);
}
export async function commonsSearch(plan,still){
  const q=new URL('https://commons.wikimedia.org/w/api.php');
  for(const [k,v] of Object.entries({action:'query',generator:'search',gsrsearch:'filemime:image/gif '+plain(plan.subject,80),gsrnamespace:'6',gsrlimit:'8',prop:'imageinfo',iiprop:'url|mime|size|extmetadata',format:'json',formatversion:'2'}))q.searchParams.set(k,v);
  const j=JSON.parse(await getBounded(q,'application/json'));
  for(const page of j?.query?.pages||[]){
    if(!still())return null;
    const i=page.imageinfo?.[0],l=plain(i?.extmetadata?.LicenseShortName?.value),author=plain(i?.extmetadata?.Artist?.value);
    if(!i||i.mime!=='image/gif'||i.size>MAX_GIF||i.size<40||!(/^(?:CC0(?: 1\.0)?|Public domain|CC BY(?:-SA)? [234]\.0)$/i.test(l)))continue;
    const name=plain(page.title?.replace(/^File:/,''),120);
    const words=plan.subject.toLowerCase().split(/[^a-z]+/).filter(x=>x.length>3);
    if(!words.some(w=>name.toLowerCase().includes(w)))continue;
    try{
      const gif=await getBounded(i.url,'image/gif'),part=decodeGif40(gif,10);
      return {name,gif,part,license:l,author,url:i.descriptionurl||q.toString(),id:'ai-'+createHash('sha256').update(gif).digest('hex').slice(0,24)};
    }catch{}
  }
  return null;
}
export function makeAssetPreparer({db,relay,importPack,packs}){
  db.exec("CREATE TABLE IF NOT EXISTS ai_home_imported_art (id TEXT PRIMARY KEY,name TEXT NOT NULL,source_url TEXT NOT NULL,license TEXT NOT NULL,author TEXT NOT NULL,gif BLOB NOT NULL,theme TEXT NOT NULL,created_at INTEGER NOT NULL)");
  const stored=()=>db.prepare('SELECT id,name,theme holiday,license,author,source_url FROM ai_home_imported_art ORDER BY created_at DESC LIMIT 200').all().map(x=>({...x,kind:'gif',frame_count:2,source:'AI imported library'}));
  return async (plan,still,model)=>{
    let parts=[],names=[],ids=[],origin='Existing curtain library';
    const excludedIds=new Set([plan.excludeArtworkId,...(plan.excludeArtworkIds||[])].filter(Boolean)),excludedNames=new Set(plan.excludeArtworkNames||[]),excludedShas=new Set([plan.excludeAssetSha,...(plan.excludeAssetShas||[])].filter(Boolean));
    const find=()=>{
      for(const a of scoreArtwork(plan,[...catalog(db),...stored()]).filter(a=>!excludedIds.has(a.id)&&!excludedNames.has(a.name))){
        if(!still())break;
        try{
          const row=(a.id.startsWith('ai-')?db.prepare('SELECT gif FROM ai_home_imported_art WHERE id=?'):db.prepare('SELECT gif FROM curtain_internet_art WHERE id=?')).get(a.id);
          if(!row?.gif)continue;
          const decoded=decodeGif40(row.gif,parts.length?6:10);
          if(new Set(decoded.frames.map(f=>f.toString('base64'))).size<2)continue;
          parts.push(decoded);names.push(a.name);ids.push(a.id);
          if(parts.length>=2)break;
        }catch{}
      }
    };
    find();
    if(!parts.length&&still()){
      const words=(plan.event+' '+plan.subject).toLowerCase().split(/[^a-z]+/).filter(x=>x.length>3);
      const relevant=packs.filter(p=>words.some(w=>(String(p.category)+' '+String(p.id)).toLowerCase().includes(w))).slice(0,2);
      for(const pack of relevant){if(!still())break;try{await importPack(pack)}catch{}}
      if(relevant.length){find();if(parts.length)origin='Automatically imported curtain library artwork'}
    }
    if(!parts.length&&still()){
      try{
        const a=await commonsSearch(plan,still);
        if(a&&still()&&!excludedIds.has(a.id)&&!excludedNames.has(a.name)){
          db.prepare('INSERT OR IGNORE INTO ai_home_imported_art VALUES(?,?,?,?,?,?,?,?)').run(a.id,a.name,a.url,a.license,a.author,a.gif,plan.event,Date.now());
          parts=[a.part];names=[a.name];ids=[a.id];origin='Automatically imported Wikimedia Commons · '+a.license+(a.author?' · '+a.author:'');
        }
      }catch{}
    }
    if(!parts.length&&still()){
      const art=await model.art({prompt:plan.subject+'; '+plan.event+'; '+plan.colors.join(' ')+'; centered recognizable 40x40 pixel art on black'});
      if(!art?.scene)throw Error('No suitable curtain artwork found or generated');
      parts=[animateArt(art.scene,plan)];names=[plan.subject];origin=art.sourceKind==='model'?'Local AI generated artwork':'Local fallback artwork';
    }
    if(!still())throw Error('AI Home was disabled during planning');
    let input=closeLoop(parts),result,lastError,finalFrames,finalTimes;
    // Limit Nano storage and transfer; progressively sample if the compiled loop is too large.
    for(let limit of [22,14,9,5]){
      try{
        const raw=input.frames.slice(0,-1),delays=input.delays.slice(0,-1),n=Math.min(limit,raw.length);
        const frames=[],times=[];
        for(let i=0;i<n;i++){const a=Math.floor(i*raw.length/n),z=Math.floor((i+1)*raw.length/n);frames.push(raw[a]);times.push(Math.min(3000,delays.slice(a,z).reduce((x,y)=>x+y,0)))}
        frames.push(frames[0]);times.push(times[0]);
        if(!still())throw Error('AI Home disabled');
        result=await relay.stageAiAsset({...input,frames,delays:times,name:plan.theme+' — '+names.join(' / ')},still);if(excludedShas.has(result.sha256))throw Error('Rejected animation repeated');finalFrames=frames;finalTimes=times;break;
      }catch(e){result=null;lastError=e}
    }
    if(!result)throw lastError||Error('Curtain animation could not be compiled');
    return {sha256:result.sha256,name:names.join(' / '),source:origin,id:ids[0],ids,preview:'data:image/png;base64,'+encode40PNG(Buffer.from(finalFrames[0],'base64')).toString('base64'),animationPreview:finalFrames.map(f=>'data:image/png;base64,'+encode40PNG(Buffer.from(f,'base64')).toString('base64')),animationDelays:finalTimes};
  };
}
