#!/usr/bin/env python3
import pathlib, re, sys
p=pathlib.Path(sys.argv[1])
def replace(s,a,b):
    if s.count(a)!=1: raise RuntimeError('Expected unique source anchor: '+a[:100])
    return s.replace(a,b,1)
def edit(file,fn):
    f=p/file
    f.write_text(fn(f.read_text()))
def core(s):
    helper=r'''
// AI Home overlay: the original calendar, manual overrides and custom schedules stay intact.
function aiHomeAuthority() {
    const a=parsedMeta("ai_home_authority_v2",null);
    return a&&typeof a.enabled==="boolean"?a:{enabled:false,revision:0,holdUntil:0,plans:[]};
}
function aiHomeScene(a,now) {
    if(!a.enabled)return null;
    const plan=a.holdUntil>now?null:a.plans.find(p=>p.start<=now&&now<p.end);
    return plan?{...plan.scene,power:true}:offScene();
}
function validateAiHomeAuthority(input) {
    if(!input||typeof input.enabled!=="boolean"||!Number.isSafeInteger(input.revision)||input.revision<0||
       !Number.isSafeInteger(input.holdUntil)||input.holdUntil<0||!Array.isArray(input.plans)||input.plans.length>7)
        throw Error("Invalid AI authority");
    const plans=input.plans.map(p=>{
      const sc=p.scene;
      if(!/^\d{4}-\d{2}-\d{2}$/.test(p.night)||!Number.isSafeInteger(p.start)||!Number.isSafeInteger(p.end)||
        p.end<=p.start||p.end-p.start>36*3600000||!sc||sc.power!==true||
        !Number.isInteger(sc.brightness)||sc.brightness<1||sc.brightness>100||
        !["Static","Flow1","Flow2","Cycle","Streamlight","Twinkle","Breathe"].includes(sc.effect)||
        !Number.isInteger(sc.speed)||sc.speed<1||sc.speed>5||!Array.isArray(sc.colors)||sc.colors.length<2||sc.colors.length>8||
        !sc.colors.every(c=>Number.isInteger(c)&&c>=0&&c<=0xffffff))throw Error("Invalid AI scene");
      return {night:p.night,start:p.start,end:p.end,theme:String(p.theme||"AI Home").slice(0,90),scene:{power:true,brightness:sc.brightness,effect:sc.effect,speed:sc.speed,colors:sc.colors}};
    }).sort((x,y)=>x.start-y.start);
    if(plans.some((p,i)=>i&&plans[i-1].end>p.start))throw Error("Overlapping AI plans");
    return {enabled:input.enabled,revision:input.revision,holdUntil:input.holdUntil,plans};
}
'''
    s=replace(s,'let reconciling = false;',helper+'\nlet reconciling = false;')
    s=replace(s,'const rows = scheduleRows(), calendar = effectiveCalendarConfig();','const rows = scheduleRows(), calendar = effectiveCalendarConfig(), aiAuthority=aiHomeAuthority(), aiScene=aiHomeScene(aiAuthority,now);')
    s=replace(s,'if (!ignoreOverride && override?.active) {','if (!aiAuthority.enabled && !ignoreOverride && override?.active) {')
    s=replace(s,'const automationEnabled = rows.length > 0 || !!calendar?.settings?.enabled;','const automationEnabled = aiAuthority.enabled || rows.length > 0 || !!calendar?.settings?.enabled;')
    s=replace(s,'const active = resolved[name], testHalloween = !active && cal?.id === TEST_HALLOWEEN_EVENT_ID;','const active = resolved[name], testHalloween = !aiAuthority.enabled && !active && cal?.id === TEST_HALLOWEEN_EVENT_ID;')
    s=replace(s,'const scene = testHalloween\n','const scene = aiAuthority.enabled ? aiScene : testHalloween\n')
    s=replace(s,'const reason = active\n','const reason = aiAuthority.enabled ? "AI Home autonomous schedule" : active\n')
    # Uses the same authenticated internal request dispatcher as calendar and control.
    anchor='if (method === "GET" && path === "/api/calendar") {'
    route=r'''if (path === "/api/ai-home-authority") {
            const prior=aiHomeAuthority();
            if(method==="GET")return json(res,200,{ok:true,enabled:prior.enabled,revision:prior.revision,active:prior.enabled&&prior.holdUntil<=Date.now()&&prior.plans.some(p=>p.start<=Date.now()&&Date.now()<p.end),holdUntil:prior.holdUntil,planCount:prior.plans.length});
            if(method!=="POST")return json(res,405,{ok:false,error:"Unsupported method"});
            let next;
            try{next=validateAiHomeAuthority(await readJson(req));}catch{return json(res,400,{ok:false,error:"Invalid AI authority payload"});}
            if(next.revision<prior.revision)return json(res,409,{ok:false,error:"Stale AI authority"});
            if(next.revision===prior.revision&&JSON.stringify(next)!==JSON.stringify(prior))return json(res,409,{ok:false,error:"AI authority revision conflict"});
            setMeta("ai_home_authority_v2",JSON.stringify(next));
            const result=(prior.enabled||next.enabled)?await reconcile(false,true):null;
            // Original active manual overrides were never replaced in storage.
            // Reapply those scenes after removing the overlay, if still valid.
            if(prior.enabled&&!next.enabled&&(meta("automation_owner")||"oracle")==="oracle"){
              const o=parsedMeta("override",null);
              if(o?.active&&(!o.expiresAt||o.expiresAt>Date.now())){
                for(const name of targetNames(String(o.target||"All"))){
                  try{await applyScheduled(name,safeScene(o.scenes?.[name]||o.scene,DEFAULT_SCENE),"AI Home disabled; restore manual scene");}catch{}
                }
              }
            }
            return json(res,200,{ok:true,enabled:next.enabled,revision:next.revision,reconcile:result});
        }
        '''
    return replace(s,anchor,route+anchor)
def bridge(s):
    helper=r'''
 // AI is a separate visual authority. Staging does not touch manual slots.
 const aiAuthority=()=>get('aiHomeAuthorityV2',{enabled:false,revision:0,holdUntil:0,plans:[]});
 const aiCurrent=()=>{const a=aiAuthority();return a.enabled&&a.holdUntil<=now()?a.plans.find(p=>p.start<=now()&&now()<p.end):null;};
 function aiHomePlayback(){
   const a=aiAuthority(),p=aiCurrent(),applied=get('aiHomeAppliedV2',null);
   const receipt=applied?.commandId?prepare('SELECT state,result FROM curtain_commands WHERE id=?').get(applied.commandId):null;
   let result={};try{result=JSON.parse(receipt?.result||'{}')}catch{}
   return {enabled:a.enabled,active:!!p,night:p?.night||null,sha256:p?.assetSha||null,online:status().online===true,connected:status().curtain?.connected===true,commandState:receipt?.state||null,bleTransmitted:result.bleTransmitted===true,physicalPlaybackConfirmed:result.physicalPlaybackConfirmed===true,phase:masterOffActive()?'Master OFF':p?(receipt?.state||'waiting for device'):'Outside show window'};
 }
 async function stageAiAsset(input,still){
   const a=await compileAssetAsync(input);
   if(!still())throw fail(409,'AI planning cancelled');
   if(a.format!=='jh2-nano-seamless-delta-v1'||a.frames<2||a.frames>24||a.loop!==true||a.bytes.length>102400)
     throw fail(422,'AI animation exceeds the verified Nano playback envelope');
   const name=String(input.name||'AI Home animation').slice(0,100);
   return transaction(()=>{
     const meta={format:a.format,frames:a.frames,loop:true,originalBytes:a.bytes.length,nanoCached:false,seamless:true,changedPixels:a.changedPixels,packetCount:a.packetCount,name,aiHome:true};
     prepare('INSERT OR IGNORE INTO curtain_assets VALUES(?,?,?,?)').run(a.sha256,a.bytes,JSON.stringify(meta),now());
     const lease=(get('aiHomeStagedV2',[])||[]).filter(x=>x.until>now()&&x.sha!==a.sha256);
     lease.push({sha:a.sha256,until:now()+3600000});put('aiHomeStagedV2',lease.slice(-8));
     manifestCache.delete(a.sha256);return {ok:true,sha256:a.sha256,bytes:a.bytes.length};
   });
 }
 function cancelAiPending(){
   prepare("UPDATE curtain_commands SET state='superseded' WHERE source='ai-home' AND state IN ('queued','downloaded')").run();signal();
 }
 function aiHomeTick(){
   const a=aiAuthority();if(!a.enabled)return;
   if(masterOffActive()){put('aiHomeAppliedV2',null);return;}
   const p=aiCurrent(),key=p?p.night+':'+p.assetSha:'off';
   const old=get('aiHomeAppliedV2',null),receipt=old?.commandId?prepare('SELECT state FROM curtain_commands WHERE id=?').get(old.commandId):null;
   if(old?.key===key&&receipt&&['queued','downloaded','applied'].includes(receipt.state))return;
   if(old?.key===key&&now()-Number(old.at||0)<30000)return;
   const live=status();if(live.online!==true||live.curtain?.connected!==true)return;
   cancelAiPending();
   if(!p){
     const c=enqueue('power',{on:false},null,'ai-home');
     put('aiHomeAppliedV2',{key,at:now(),commandId:c.id});return;
   }
   if(!hasAsset(p.assetSha))throw fail(409,'AI curtain asset missing');
   enqueue('power',{on:true},null,'ai-home');
   const c=enqueue('asset',{sha256:p.assetSha},null,'ai-home');
   put('aiHomeAppliedV2',{key,at:now(),commandId:c.id});
 }
 function setAiHomeAuthority(a){
   const old=aiAuthority();
   if(a.revision<old.revision)throw fail(409,'Stale curtain AI authority');
   if(a.enabled&&!old.enabled){
     put('aiHomeManualSnapshotV2',{desired:get('desired',{}),last:get('curtainLastPlayableV1',null),sequence:get('curtainShowSequenceV2',null),manualUntil:get('manualUntil',0),scheduleActive:get('scheduleActive',null),holds:linkedManualHolds()});
     put('curtainShowSequenceV2',null);put('manualUntil',0);clearLinkedManualHolds();put('startupShowRecoveryPending',false);
     prepare("UPDATE curtain_commands SET state='superseded' WHERE state IN ('queued','downloaded') AND action IN ('asset','effect','nativePlay','sequenceStart','sequenceStop','assetStop','power') AND source!='master-off'").run();
   }
   put('aiHomeAuthorityV2',a);
   if(a.enabled!==old.enabled||a.holdUntil!==old.holdUntil)put('aiHomeAppliedV2',null);
   if(!a.enabled&&old.enabled){
     cancelAiPending();
     const snapshot=get('aiHomeManualSnapshotV2',null);
     if(snapshot){
       put('desired',snapshot.desired||{});put('curtainLastPlayableV1',snapshot.last||null);
       put('manualUntil',snapshot.manualUntil||0);put('linkedManualHolds',snapshot.holds||{});
       put('scheduleActive',null);
       put('curtainShowSequenceV2',null);
       if(!masterOffActive()&&old.plans.some(p=>p.start<=now()&&now()<p.end)&&snapshot.desired?.power?.payload?.on===true){
         const selected=startupShow();
         try{
           if(selected?.mode==='sequence')startShowSequence(selected,{automatic:true});
           else if(selected?.sha256)enqueue('asset',{sha256:selected.sha256},null,'recovery');
           else if(snapshot.last&&['asset','effect','nativePlay'].includes(snapshot.last.action))enqueue(snapshot.last.action,snapshot.last.payload,null,'schedule');
         }catch{}
       }
       put('aiHomeManualSnapshotV2',null);
     }
     signal();return {ok:true};
   }
   if(a.enabled)aiHomeTick();
   return {ok:true};
 }
'''
    s=replace(s,' // Oracle-owned preferred show, independent of the latest manual single effect.',helper+'\n // Oracle-owned preferred show, independent of the latest manual single effect.')
    s=replace(s,' function startupShow(){',' function startupShow(){if(aiAuthority().enabled)return null;return manualStartupShow();}\n function manualStartupShow(){')
    anchor="const protectedSha=new Set([slot().active_sha,slot().pending_sha,desiredSha,rememberedSha,startupShow()?.sha256].filter(Boolean));"
    s=replace(s,anchor,anchor.replace("startupShow()?.sha256","manualStartupShow()?.sha256")+r'''
   const ai=aiAuthority(),snapshot=get('aiHomeManualSnapshotV2',null);
   for(const sha of [...(ai.plans||[]).map(p=>p.assetSha),...(get('aiHomeStagedV2',[])||[]).filter(x=>x.until>now()).map(x=>x.sha),snapshot?.desired?.visual?.payload?.sha256,snapshot?.last?.payload?.sha256,...(snapshot?.sequence?.items||[]).map(x=>x.sha256),...(manualStartupShow()?.items||[]).map(x=>x.sha256)])if(sha)protectedSha.add(sha);
''')
    s=replace(s," function enqueue(action,payload={},idempotency=null,source='manual'){",r''' function enqueue(action,payload={},idempotency=null,source='manual'){
   if(aiAuthority().enabled&&source!=='ai-home'&&source!=='master-off'&&['asset','effect','nativePlay','sequenceStart','sequenceStop','assetStop','power','brightness'].includes(action)){
     if(!(action==='power'&&(payload?.on??payload?.value)===false&&source==='manual'))
       throw fail(409,'AI Home controls the curtain; disable AI Home to change its animation');
   }''')
    s=replace(s,"(source==='show'&&get('curtainShowSequenceV2',null)?.items?.some(x=>x.sha256===payload.sha256));","(source==='show'&&get('curtainShowSequenceV2',null)?.items?.some(x=>x.sha256===payload.sha256))||\n       (source==='ai-home'&&aiAuthority().plans.some(x=>x.assetSha===payload.sha256));")
    s,n=re.subn(r"(function tick\(\)\{\s*)if\(masterOffActive\(\)\)\{enforceMasterOff\(\);return;\}\s*releaseMasterOffCurtain\(\);",r"\1if(masterOffActive()){if(aiAuthority().enabled&&get('aiHomeAppliedV2',null))put('aiHomeAppliedV2',null);enforceMasterOff();return;}\n   releaseMasterOffCurtain();\n   if(aiAuthority().enabled){aiHomeTick();return;}",s,count=1)
    if n!=1:raise RuntimeError('Missing curtain tick scheduler anchor')
    s=replace(s,"try{rememberPlayable(old.action,JSON.parse(old.payload),at);}","try{if(old.source!=='ai-home')rememberPlayable(old.action,JSON.parse(old.payload),at);}")
    s=replace(s,"return {assetPreview,status,masterOffActive,","return {stageAiAsset,setAiHomeAuthority,aiHomePlayback,assetPreview,status,masterOffActive,")
    # An AI plan is server authority even during the previous manual hold.
    s=s.replace("""(local?" AND source IN ('manual','status-read')":"")""","""(local&&!aiAuthority().enabled?" AND source IN ('manual','status-read')":"")""")
    return s
def gateway(s):
    s=replace(s,'import {createAiHome as jh2CreateAiHome} from "./ai_home.mjs";','import {createGatewayAuthority} from "./ai_home_gateway_authority.mjs";')
    s,n=re.subn(r'const jh2AiHomeDispatch=jh2CreateAiHome\([^\n]+\);','''let jh2AiHomeInstance;
const jh2AiHome=()=>jh2AiHomeInstance??=createGatewayAuthority({db,meta,put,config,location:nightLocation,relay:curtainRelay,upstream,importPack:async p=>{await internetArtImport(p.id);await internetArtImportPngs(p)},packs:INTERNET_ART_PACKS});
const jh2AiHomeDispatch=(op,input)=>jh2AiHome().dispatch(op,input);
const jh2AiEnabled=()=>meta("aiHomeAuthorityV2",null)?.enabled===true;''',s,count=1)
    if n!=1:raise RuntimeError('Missing previous preview initialization')
    # Keep planning on the existing gateway schedule heartbeat.
    s=replace(s,'const scheduleOffGuardTimer=setInterval(()=>void scheduleOffGuardTick(),60000);','const scheduleOffGuardTimer=setInterval(()=>{void jh2AiHome().tick().catch(()=>{});void scheduleOffGuardTick();},60000);')
    for n in ['nightLockTick','white2PolicyTick','whiteWindowGateTick','orphanWhiteTick']:
        s=replace(s,'async function '+n+'(){','async function '+n+'(){\n if(jh2AiEnabled())return;')
    s=replace(s,'if(path==="/ai-home"&&method==="GET"){const b=jh2AiHomeRead(new URL("./web/ai-home.html",import.meta.url));','if(path==="/ai-home"&&method==="GET"){res.writeHead(302,{location:"./#ai-home","cache-control":"no-store"});return res.end();}\n   if(path==="/ai-home-old-preview-disabled"&&method==="GET"){const b=jh2AiHomeRead(new URL("./web/ai-home.html",import.meta.url));')
    # Disable the old manual controls while AI is active, except for the master OFF safety path.
    s,n=re.subn(r"(const master=body\?\.master===true;\s*)(if\(master)",r'\1if(jh2AiEnabled()&&!(master&&typeof body.power==="boolean"))throw fail(409,"AI Home is enabled; disable it to use manual lighting controls");\n     \2',s,count=1)
    if n!=1:raise RuntimeError('Missing master control anchor')
    # Avoid a second manual nightly override competing with the AI layer.
    s=replace(s,'if(method==="POST"&&path==="/api/tonight-options"){','if(method==="POST"&&path==="/api/tonight-options"){\n     if(jh2AiEnabled())throw fail(409,"AI Home selects tonight’s show automatically");')
    return s
def html(s):
    s,n=re.subn(r'<a id="jh2-ai-home-link"[^>]*>AI Home</a>','',s,count=1)
    if n!=1:raise RuntimeError('Floating preview link not found')
    s=replace(s,'<button class="tab" data-tab="settings">Settings</button>','<button class="tab" data-tab="ai-home">AI Home</button>\n    <button class="tab" data-tab="settings">Settings</button>')
    page=r'''<section class="page" data-page="ai-home">
    <div class="panel" id="aiHomeDashboard">
      <div class="aihHero"><div><div class="aihEyebrow">AUTONOMOUS SHOW DIRECTOR</div><h2>AI Home</h2><p class="sub">Calendar to curtain. Automatically.</p></div><div class="aihState" id="aihState">Connecting</div></div>
      <div class="aihSwitchRow"><div><strong>AI Home control</strong><p class="sub" id="aihControlText">Checking scheduler…</p></div><button class="btn aihSwitch" type="button" id="aihToggle" role="switch" aria-checked="false" disabled>OFF</button></div>
      <div class="aihProgress" id="aihProgress" role="status">Loading local AI status…</div>
      <div class="aihPlanHeading"><strong>Next seven nights</strong><span id="aihModel">Local AI</span></div>
      <div id="aihPlans" class="aihPlans"><p class="sub">No AI plan yet.</p></div>
      <div class="aihDevice" id="aihDevice"></div>
      <button class="btn aihStop" type="button" id="aihStop" disabled>Stop tonight</button>
      <p class="sub">Stopping tonight does not disable AI or prevent tomorrow’s show. Switching AI off returns control to your original Jason Home 2 settings.</p>
    </div>
  </section>
  '''
    s=replace(s,'<section class="page" data-page="settings">',page+'<section class="page" data-page="settings">')
    style=r'''<style>
#aiHomeDashboard{display:grid;gap:16px;padding:18px;max-width:880px;margin:0 auto}
#aiHomeDashboard h2{margin:3px 0;font-size:27px;letter-spacing:-.6px}
#aiHomeDashboard p{margin:4px 0;line-height:1.45}
.aihHero,.aihSwitchRow,.aihPlanHeading{display:flex;justify-content:space-between;align-items:center;gap:12px}
.aihEyebrow{font-size:10px;letter-spacing:1.4px;font-weight:800;opacity:.72}
.aihState{border:1px solid #4d84c0;border-radius:999px;padding:6px 10px;font-size:12px;white-space:nowrap}
.aihState[data-on="true"]{border-color:#63cba8;color:#63cba8}
.aihSwitchRow,.aihCard,.aihDevice{border:1px solid rgba(112,164,220,.25);border-radius:13px;padding:13px;background:rgba(32,68,108,.12)}
.aihSwitch{min-width:74px;min-height:42px;font-weight:800;border-radius:22px}
.aihSwitch[aria-checked="true"]{background:#14765e;color:white;border-color:#2cb490}
.aihProgress{font-size:13px;min-height:19px;color:inherit;opacity:.9}
.aihPlans{display:grid;gap:10px}
.aihPlanHeading span{font-size:11px;opacity:.7}
.aihCard{display:grid;gap:9px}
.aihCardTop{display:flex;align-items:flex-start;gap:12px;justify-content:space-between}
.aihCard h3{margin:3px 0;font-size:20px}
.aihCard .aihDate{font-size:11px;opacity:.75}
.aihPreview{width:76px;height:76px;image-rendering:pixelated;object-fit:contain;background:#000;border:1px solid #42688e;border-radius:8px;flex-shrink:0}
.aihColors{display:flex;gap:5px}.aihRegen{min-height:40px;text-align:left}.aihCard[data-pending=true]{opacity:.85}.aihPreview{width:110px;height:110px}.aihColors i{height:20px;flex:1;border-radius:4px;min-width:12px;border:1px solid rgba(255,255,255,.2)}
.aihMeta{font-size:12px;line-height:1.5;opacity:.82}.aihDevice{font-size:12px;line-height:1.6}
.aihStop{width:100%;min-height:44px}
@media(max-width:420px){#aiHomeDashboard{padding:13px;gap:12px}.aihPreview{width:64px;height:64px}}
</style>'''
    s=replace(s,'</body>',style+'<script defer src="./ai-home.js"></script></body>')
    return s
def nav(s):
    for a,b in [
      ('settings:["settings","Settings"]','"ai-home":["spark","AI Home"],settings:["settings","Settings"]'),
      ('settings:["Your home, your way","Settings"]','"ai-home":["Autonomous show director","AI Home"],settings:["Your home, your way","Settings"]'),
      ('settings:["06 / CONFIGURE","System settings"]','"ai-home":["06 / AUTONOMOUS","AI Home"],settings:["07 / CONFIGURE","System settings"]'),
      ('settings:"Schedule rules, connected controllers, restoration and configuration."','"ai-home":"Your local AI chooses and runs every nightly show.",settings:"Schedule rules, connected controllers, restoration and configuration."'),
      ('curtain:"CURTAIN",settings:"SYSTEM"','curtain:"CURTAIN","ai-home":"AI HOME",settings:"SYSTEM"')]:
        s=replace(s,a,b)
    return s
edit('core/server.js',core)
edit('curtain_bridge.mjs',bridge)
edit('server.mjs',gateway)
edit('night_resolver.mjs',lambda s:replace(s,'function nightBounds(cfg,day,lat,lon,tz){','export function nightBounds(cfg,day,lat,lon,tz){'))
edit('web/anderson_home.html',html)
edit('web/v3_mockup.js',nav)
print('All exact source anchors matched; staged scheduler and interface edits.')
