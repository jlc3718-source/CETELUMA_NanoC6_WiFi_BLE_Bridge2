// Jason Home 2 adapter. The gateway's original scheduler remains the clock.
import {calendarObservances,scoreArtwork,decodeGif40,animateArt,closeLoop,holidayPalette,holidayCompatible} from './ai_home_autonomous.mjs';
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
  return db.prepare("SELECT a.id,a.name,a.kind,a.frame_count,a.category,a.source,a.license,a.sha256,coalesce(t.holiday,a.holiday) holiday,t.subject,t.tags,CASE WHEN f.id IS NOT NULL THEN 1 ELSE 0 END AS funimada FROM curtain_internet_art a LEFT JOIN curtain_internet_tags t ON t.id=a.id LEFT JOIN curtain_funimada_optimization f ON f.id=a.id WHERE a.parent_sequence IS NULL AND a.kind='gif' AND a.frame_count>1 AND a.id NOT IN (SELECT id FROM curtain_internet_hidden_gallery) AND a.id NOT IN (SELECT id FROM curtain_internet_to_import WHERE state='pending')").all().map(a=>{let tags=[];try{tags=JSON.parse(a.tags||'[]')}catch{}return {...a,tags,library:sourceLibrary(a)}});
}

export function sourceLibrary(a){
 if(a.library)return a.library;
 if(a.funimada||/funimada/i.test([a.source,a.name,a.id].join(' ')))return 'Funimada';
 return 'Internet Art';
}
export function factoryCatalog(db){
 return db.prepare("SELECT g.effect_id,g.frame_count,g.sha256,e.effect_type FROM curtain_factory_gifs g LEFT JOIN curtain_factory_examples e ON e.effect_id=g.effect_id WHERE g.frame_count>1 AND g.effect_id BETWEEN 0 AND 50 ORDER BY g.effect_id").all().map(r=>({id:'factory-'+r.effect_id,effectId:r.effect_id,name:'SmartDawn E-'+r.effect_id,kind:'gif',frame_count:r.frame_count,sha256:r.sha256,category:r.effect_type||'scene',library:'SmartDawn'}));
}
export function paletteFit(frames,palette){
 const targets=palette.map(c=>[1,3,5].map(i=>parseInt(c.slice(i,i+2),16)));
 if(!targets.length)return 0;
 let good=0,total=0;
 for(const f of frames){for(let i=0;i<f.length;i+=16){
   const rgb=[f[i],f[i+1],f[i+2]],max=Math.max(...rgb),min=Math.min(...rgb);
   if(max<35)continue;
   const norm=rgb.map(v=>v*255/max);
   const d=Math.min(...targets.map(t=>{const tm=Math.max(...t);if(!tm)return 1e6;return norm.reduce((v,x,j)=>v+(x-t[j]*255/tm)**2,0)}));
   total++;if(d<9500)good++;
 }}
 return total?good/total:0;
}
export function rankSourceCandidates(plan,items,used={}){
 const by=Object.groupBy(items,x=>sourceLibrary(x));
 const ranked=[];
 for(const [source,rows] of Object.entries(by)){
  for(const a of scoreArtwork(plan,rows))ranked.push({...a,library:source,rank:a.score+(source==='Internet Art'?2:0)-Math.min(12,(used[source]||0)*3)});
 }
 return ranked.sort((a,b)=>b.rank-a.rank||a.name.localeCompare(b.name));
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
// The original pack handlers were deployed outside the tracked source. Rebuild
// the needed holiday import path using the existing bounded Commons importer.
// Persist original bytes and attribution, without overwriting existing art.
export function ensureImportLibrary(db){
  db.exec("CREATE TABLE IF NOT EXISTS ai_home_imported_art (id TEXT PRIMARY KEY,name TEXT NOT NULL,source_url TEXT NOT NULL,license TEXT NOT NULL,author TEXT NOT NULL,gif BLOB NOT NULL,theme TEXT NOT NULL,created_at INTEGER NOT NULL)");
}
export function createLicensedPackImporter({db,search=commonsSearch,clock=Date.now}){
  ensureImportLibrary(db);
  const packs=[
    ['Christmas','Christmas tree'],['Halloween','Jack-o-lantern'],['Thanksgiving','Thanksgiving turkey'],
    ['Breast Cancer Awareness','Pink ribbon'],['Independence Day','American flag'],
    ['Valentine','Valentine heart'],['St. Patrick','Shamrock'],['Easter','Easter bunny'],
    ['Mother’s Day','Mother’s Day flowers'],['Father’s Day','Father’s Day'],['New Year','New Year fireworks'],
    ['Hanukkah','Hanukkah menorah'],['Veterans Day','Veterans Day flag']
  ].map(([category,subject],i)=>({id:'licensed-holiday-'+i,category,subject}));
  async function importPack(pack,plan,still=()=>true){
    if(!packs.some(p=>p.id===pack.id&&p.category===pack.category)||!still())return null;
    const context={...plan,subject:plan?.subject||pack.subject,event:plan?.event||pack.category};
    const art=await search(context,still);
    if(!art||!still()||!holidayCompatible(context,art,true))return null;
    if(!/^(?:CC0(?: 1\\.0)?|Public domain|CC BY(?:-SA)? [234]\\.0)$/i.test(art.license||''))throw Error('Unapproved artwork license');
    const u=new URL(art.url);if(u.protocol!=='https:'||u.hostname!=='commons.wikimedia.org'||u.username||u.password||u.port)throw Error('Unapproved attribution URL');
    const bytes=Buffer.from(art.gif);
    if(bytes.length>MAX_GIF)throw Error('Artwork too large');
    const part=decodeGif40(bytes,10);if(new Set(part.frames.map(f=>f.toString('base64'))).size<2)throw Error('Artwork has no motion');
    if(!still())return null;
    const sha=createHash('sha256').update(bytes).digest('hex'),id='ai-'+sha.slice(0,24);
    const existing=db.prepare('SELECT id,gif FROM ai_home_imported_art WHERE id=?').get(id);
    if(existing&&createHash('sha256').update(existing.gif).digest('hex')!==sha)throw Error('Artwork identifier collision');
    db.prepare('INSERT OR IGNORE INTO ai_home_imported_art VALUES(?,?,?,?,?,?,?,?)').run(id,plain(art.name,120),u.href,art.license,plain(art.author),bytes,context.event,clock());
    return {id,sha256:sha,imported:!existing};
  }
  return {packs,importPack};
}
export function makeAssetPreparer({db,relay,importPack,packs,vision=null}){
  db.exec("CREATE TABLE IF NOT EXISTS ai_home_imported_art (id TEXT PRIMARY KEY,name TEXT NOT NULL,source_url TEXT NOT NULL,license TEXT NOT NULL,author TEXT NOT NULL,gif BLOB NOT NULL,theme TEXT NOT NULL,created_at INTEGER NOT NULL)");
  const stored=()=>Array.from(db.prepare('SELECT id,name,theme holiday,license,author,source_url,gif FROM ai_home_imported_art ORDER BY created_at DESC LIMIT 200').iterate(),x=>({id:x.id,name:x.name,holiday:x.holiday,license:x.license,author:x.author,source_url:x.source_url,sha256:createHash('sha256').update(x.gif).digest('hex'),kind:'gif',frame_count:2,source:'AI imported library',library:'Internet Art'}));
  return async (plan,still,model)=>{
    let parts=[],names=[],ids=[],sourceHashes=[],libraries=[],origin='Existing curtain library';
    const used=plan.sourceUsage||{},excludedSourceHashes=new Set(plan.excludeSourceHashes||[]);
    const excludedIds=new Set([plan.excludeArtworkId,...(plan.excludeArtworkIds||[])].filter(Boolean)),excludedNames=new Set(plan.excludeArtworkNames||[]),excludedShas=new Set([plan.excludeAssetSha,...(plan.excludeAssetShas||[])].filter(Boolean));
    const find=()=>{
      const allowed=a=>!excludedIds.has(a.id)&&!excludedNames.has(a.name)&&!excludedSourceHashes.has(a.sha256);
      const decorate=a=>{const v=vision?.lookup(a.sha256);if(v?.review==='rejected'||v?.review==='unreadable')return null;if(v&&(v.confirmed||v.confidence==='high'||v.confidence==='medium')){const known=v.holiday!=='Unclassified';return {...a,originalName:a.name,name:v.label,holiday:known?v.holiday:v.confirmed?'Unclassified':a.holiday,subject:v.label,tags:v.confirmed?[v.label,v.holiday]:[...(a.tags||[]),v.label],category:v.confirmed?'':a.category,visual:v};}return a;};
      const factories=factoryCatalog(db).filter(allowed).map(decorate).filter(Boolean);
      const ranked=rankSourceCandidates(plan,[...catalog(db),...stored(),...factories.filter(a=>a.visual&&(a.visual.confirmed||a.visual.confidence==='high'))].filter(allowed).map(decorate).filter(Boolean),used).sort((a,b)=>(b.rank+(b.visual?.confirmed?12:b.visual?.confidence==='high'?5:0))-(a.rank+(a.visual?.confirmed?12:a.visual?.confidence==='high'?5:0)));
      const readBytes=a=>a.library==='SmartDawn'?db.prepare('SELECT gif FROM curtain_factory_gifs WHERE effect_id=?').get(a.effectId)?.gif:a.id.startsWith('ai-')?db.prepare('SELECT gif FROM ai_home_imported_art WHERE id=?').get(a.id)?.gif:db.prepare('SELECT gif FROM curtain_internet_art WHERE id=?').get(a.id)?.gif;
      const selected=[],fingerprints=new Set(excludedSourceHashes);
      const add=(a,bytes,fitRequired=false)=>{
        if(!bytes||!still()||!holidayCompatible(plan,a,true))return false;
        try{
          const hash=createHash('sha256').update(bytes).digest('hex');
          if(fingerprints.has(hash)||vision?.lookup(hash)?.review==='rejected')return false;
          const decoded=decodeGif40(bytes,8);
          if(new Set(decoded.frames.map(f=>f.toString('base64'))).size<2)return false;
          const fit=paletteFit(decoded.frames,holidayPalette(plan)?.allowed||plan.colors);
          if(fitRequired&&fit<.78)return false;
          fingerprints.add(hash);
          selected.push({a,decoded,hash,fit});return true;
        }catch{return false}
      };
      // A themed primary is chosen across both Internet Art and Funimada; the
      // numeric SmartDawn scenes cannot be assumed to depict a named holiday.
      for(const a of ranked){
        if(!still()||selected.length>=1)break;
        add(a,readBytes(a));
      }
      // Search all unused factory patterns by the real frame palette. Use a
      // compatible pattern as a second segment, never an unrelated scene.
      const factory=factories.filter(a=>holidayCompatible(plan,a,true)&&(a.category==='pattern'||!holidayPalette(plan)));
      const compatible=[];
      for(const a of factory){
        if(!still())break;
        try{
          const row=db.prepare('SELECT gif FROM curtain_factory_gifs WHERE effect_id=?').get(a.effectId);
          if(!row?.gif)continue;
          const hash=createHash('sha256').update(row.gif).digest('hex');if(fingerprints.has(hash)||vision?.lookup(hash)?.review==='rejected')continue;
          const decoded=decodeGif40(row.gif,6);
          const fit=paletteFit(decoded.frames,holidayPalette(plan)?.allowed||plan.colors);
          if(fit>=.78&&new Set(decoded.frames.map(f=>f.toString('base64'))).size>1)compatible.push({a,decoded,hash,fit});
        }catch{}
      }
      compatible.sort((a,b)=>b.fit-a.fit||a.a.effectId-b.a.effectId);
      if(compatible.length&&selected.length&&(used.SmartDawn||0)<=(used.Funimada||0)+(used['Internet Art']||0)+1){
        const a=compatible[0];fingerprints.add(a.hash);selected.push(a);
      }else if(!selected.length&&compatible.length&&!holidayPalette(plan)){
        selected.push(compatible[0]);fingerprints.add(compatible[0].hash);
      }
      if(selected.length<2&&selected.length){
        const first=selected[0].a.library;
        for(const a of [...ranked.filter(x=>x.library!==first),...ranked.filter(x=>x.library===first)]){
          if(!still()||selected.length>=2)break;
          if(selected.some(x=>x.a.id===a.id))continue;
          add(a,readBytes(a));
        }
      }
      for(const {a,decoded,hash} of selected){parts.push(decoded);names.push(a.name);ids.push(a.id);sourceHashes.push(hash);libraries.push(a.library);}
      if(libraries.length)origin=[...new Set(libraries)].join(' + ')+' · existing library';
    };
    find();
    if(!parts.length&&still()){
      const words=(plan.event+' '+plan.subject).toLowerCase().split(/[^a-z]+/).filter(x=>x.length>3);
      const relevant=packs.filter(p=>words.some(w=>(String(p.category)+' '+String(p.id)).toLowerCase().includes(w))).slice(0,2);
      for(const pack of relevant){if(!still())break;try{await importPack(pack,plan,still)}catch{}}
      if(relevant.length){find();if(parts.length)origin=[...new Set(libraries)].join(' + ')+' · automatically imported library artwork'}
    }
    if(!parts.length&&still()){
      try{
        const a=await commonsSearch(plan,still);
        if(a&&still()&&holidayCompatible(plan,a,true)&&!excludedIds.has(a.id)&&!excludedNames.has(a.name)&&!excludedSourceHashes.has(createHash('sha256').update(a.gif).digest('hex'))){
          db.prepare('INSERT OR IGNORE INTO ai_home_imported_art VALUES(?,?,?,?,?,?,?,?)').run(a.id,a.name,a.url,a.license,a.author,a.gif,plan.event,Date.now());
          parts=[a.part];names=[a.name];ids=[a.id];sourceHashes=[createHash('sha256').update(a.gif).digest('hex')];libraries=['Internet Art'];origin='Automatically imported Wikimedia Commons · '+a.license+(a.author?' · '+a.author:'');
        }
      }catch{}
    }
    if(!parts.length&&still()){
      const art=await model.art({prompt:plan.subject+'; '+plan.event+'; '+plan.colors.join(' ')+'; centered recognizable 40x40 pixel art on black'});
      if(!art?.scene)throw Error('No suitable curtain artwork found or generated');
      parts=[animateArt(art.scene,plan)];names=[plan.subject];libraries=['Local AI'];origin=art.sourceKind==='model'?'Local AI generated artwork':'Local fallback artwork';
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
    return {sha256:result.sha256,name:names.join(' / '),source:origin,id:ids[0],ids,sourceHashes,libraries,catalogVersion:4,preview:'data:image/png;base64,'+encode40PNG(Buffer.from(finalFrames[0],'base64')).toString('base64'),animationPreview:finalFrames.map(f=>'data:image/png;base64,'+encode40PNG(Buffer.from(f,'base64')).toString('base64')),animationDelays:finalTimes};
  };
}
