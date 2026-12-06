"""Targeted JH2 AI status/SQLite repair. Operates on staged source files only."""
import pathlib,sys
root=pathlib.Path(sys.argv[1])
def swap(text,old,new,label):
    if text.count(new)==1:return text
    if text.count(old)!=1:raise RuntimeError('Unexpected source: '+label)
    return text.replace(old,new,1)
def edit(name,replacements):
    p=root/name
    s=p.read_text()
    for a,b,label in replacements:s=swap(s,a,b,label)
    p.write_text(s)
edit('ai_home_vision_review.mjs',[
 ("  const write=db.prepare(\"UPDATE ai_home_vision_v1 SET analysis=?,review=?,updated=? WHERE sha=? AND review NOT IN ('confirmed','rejected')\");",
  "  if(!old.length)return {auto:0,deferred:0,unreadable:0,retry:0,migrated:0};\n  const write=db.prepare(\"UPDATE ai_home_vision_v1 SET analysis=?,review=?,updated=? WHERE sha=? AND review NOT IN ('confirmed','rejected')\");",'empty migration'),
 ("lastError=clean(e.message,150);next=clock()+3000;",
  "lastError=clean(e.message,150);next=clock()+3000;\n   if(/SQLITE_BUSY|SQLITE_LOCKED|database (?:is )?(?:locked|busy)/i.test(String(e.code||'')+' '+lastError)){next=clock()+30000;return;}",'SQLite contention'),
 ("   if(!migrated){const result=migrateSaved();migrated=true;console.log('[AI-HOME] AUTO_RECONCILIATION '+JSON.stringify(result));}",
  "   if(!migrated){const result=migrateSaved();migrated=true;console.log('[AI-HOME] AUTO_RECONCILIATION '+JSON.stringify(result));lastError=null;}",'clear migrated error')
])
edit('ai_home_autonomous.mjs',[
 ("  const calendarFor=cs=>cs.map(c=>({night:c.night,start:c.start,end:c.end,event:c.candidates?.[0]?.name||''}));",
 """  const calendarFor=cs=>cs.map(c=>({night:c.night,start:c.start,end:c.end,event:c.candidates?.[0]?.name||''}));
  // Read-only UI polling must not wait on remote scheduler contexts.
  let statusCalendar=null,statusCalendarAt=0,statusCalendarFlight=null,statusModel=false,statusModelAt=0,statusModelFlight=null;
  const bounded=async(p,ms)=>{let timer;try{return await Promise.race([p,new Promise(resolve=>{timer=setTimeout(resolve,ms)})])}finally{clearTimeout(timer)}};
  function refreshStatusCalendar(){
    if(statusCalendarFlight)return statusCalendarFlight;
    statusCalendarFlight=Promise.resolve().then(contextsFor).then(cs=>{statusCalendar=calendarFor(cs);statusCalendarAt=Date.now()}).catch(()=>{}).finally(()=>{statusCalendarFlight=null});
    return statusCalendarFlight;
  }
  function refreshStatusModel(){
    if(statusModelFlight)return statusModelFlight;
    statusModelFlight=Promise.resolve().then(()=>model.status()).then(r=>{statusModel=r?.ok===true;statusModelAt=Date.now()}).catch(()=>{statusModel=false;statusModelAt=Date.now()}).finally(()=>{statusModelFlight=null});
    return statusModelFlight;
  }""",'status read cache'),
 ("    async status(){const cs=await contextsFor();return {...publicState(),calendar:calendarFor(cs),modelReady:(await model.status()).ok===true}},",
 """    async status(){
      const now=Date.now(),jobs=[];
      if(now-statusCalendarAt>10000)jobs.push(refreshStatusCalendar());
      if(now-statusModelAt>10000)jobs.push(refreshStatusModel());
      if(jobs.length)await bounded(Promise.all(jobs),1400);
      const s=publicState(),calendarFresh=Array.isArray(statusCalendar)&&Date.now()-statusCalendarAt<30000;
      // Always read local saved plan state after waiting; cached remote context cannot overwrite edits.
      return {...s,calendar:(calendarFresh?statusCalendar:s.calendar||[]),calendarFresh,modelReady:Date.now()-statusModelAt<30000&&statusModel};
    },""",'bounded director status')
])
edit('ai_home_gateway_authority.mjs',[
 (" let ticking=false;\n const status=async()=>{\n  const s=await director.status(),r=relay.aiHomePlayback();\n  let core=null;try{core=await upstream('/api/ai-home-authority')}catch{}",
 """ let ticking=false;
 let statusCore=null,statusCoreAt=0,statusCoreFlight=null;
 const boundedCore=async()=>{
  if(Date.now()-statusCoreAt<10000)return statusCore;
  if(!statusCoreFlight)statusCoreFlight=Promise.resolve().then(()=>upstream('/api/ai-home-authority')).then(x=>{statusCore=x;statusCoreAt=Date.now()}).catch(()=>{statusCore=null;statusCoreAt=Date.now()}).finally(()=>{statusCoreFlight=null});
  let timer;try{await Promise.race([statusCoreFlight,new Promise(resolve=>{timer=setTimeout(resolve,1500)})])}finally{clearTimeout(timer)}
  return Date.now()-statusCoreAt<20000?statusCore:null;
 };
 const status=async()=>{
  const [s,core]=await Promise.all([director.status(),boundedCore()]),r=relay.aiHomePlayback();""",'bounded gateway status')
])
print('JH2_STATUS_PATCH_STAGED')
