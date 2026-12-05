#!/usr/bin/env python3
"""Replay the source-controlled AI curtain authority onto the earlier tracked bridge.
Isolated recovery candidate only. Never execute against the live /app directory."""
import ast,pathlib,sys
root=pathlib.Path(sys.argv[1]); source=pathlib.Path(sys.argv[2])
f=root/'curtain_bridge.mjs'; s=f.read_text()
def replace(a,b):
    global s
    assert s.count(a)==1, 'Curtain bridge source anchor: '+a[:90]
    s=s.replace(a,b,1)
tree=ast.parse(source.read_text())
fn=next(n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name=='bridge')
helper=next(n.value.value for n in fn.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='helper' for t in n.targets))
# Reuse the original authority, staging and playback logic, adapting only to
# the actual earlier SQLite bridge API and compiled animation format.
helper=helper.replace("const aiAuthority=()=>get('aiHomeAuthorityV2',{enabled:false,revision:0,holdUntil:0,plans:[]});","function aiAuthority(){return get('aiHomeAuthorityV2',{enabled:false,revision:0,holdUntil:0,plans:[]})}")
helper=helper.replace("const aiCurrent=()=>{","function aiCurrent(){").replace("p.end):null;};","p.end):null;}")
helper=helper.replace("await compileAssetAsync(input)","compileAsset({...input,seamlessAnimation:true})")
helper=helper.replace("prepare(","db.prepare(").replace("manifestCache.delete(a.sha256);","")
# The old bridge has no later manual sequence or startup-show helper. Preserve
# the old bridge's actual durable desired-state and manual override fields.
a=helper.index(" function setAiHomeAuthority(a){")
helper=helper[:a]+r'''
 function setAiHomeAuthority(a){
   if(!a||typeof a.enabled!=='boolean'||!Number.isSafeInteger(a.revision)||a.revision<0||
      !Number.isSafeInteger(a.holdUntil)||a.holdUntil<0||!Array.isArray(a.plans)||a.plans.length>7)
     throw fail(400,'Invalid AI curtain authority');
   for(const p of a.plans){
     if(!/^\d{4}-\d{2}-\d{2}$/.test(p.night)||!Number.isSafeInteger(p.start)||!Number.isSafeInteger(p.end)||p.end<=p.start||
        !/^[a-f0-9]{64}$/.test(p.assetSha)||!hasAsset(p.assetSha))throw fail(409,'Invalid or missing AI curtain asset');
   }
   const old=aiAuthority();
   if(a.revision<old.revision)throw fail(409,'Stale curtain AI authority');
   if(a.revision===old.revision&&JSON.stringify(a)!==JSON.stringify(old))throw fail(409,'Conflicting curtain authority revision');
   if(a.enabled&&!old.enabled){
     put('aiHomeManualSnapshotV2',{desired:get('desired',{}),manualUntil:get('manualUntil',0),scheduleActive:get('scheduleActive',null)});
     put('manualUntil',0);put('scheduleActive',null);
     db.prepare("UPDATE curtain_commands SET state='superseded' WHERE state IN ('queued','downloaded') AND action IN ('asset','effect','nativePlay','sequenceStart','sequenceStop','assetStop','power') AND source!='master-off'").run();
   }
   put('aiHomeAuthorityV2',a);
   if(a.enabled!==old.enabled||a.holdUntil!==old.holdUntil)put('aiHomeAppliedV2',null);
   if(!a.enabled&&old.enabled){
     cancelAiPending();
     const snapshot=get('aiHomeManualSnapshotV2',null);
     if(snapshot){put('desired',snapshot.desired||{});put('manualUntil',snapshot.manualUntil||0);put('scheduleActive',null);}
     put('aiHomeManualSnapshotV2',null);
     signal();
     return {ok:true};
   }
   if(a.enabled)aiHomeTick();
   return {ok:true};
 }
 // A candidate-local persisted guard; gateway's later master-OFF integration
 // must be verified separately before this candidate can be deployed.
 function masterOffActive(){return Number(get('masterOffUntil',0))>now();}
 function setMasterOffUntil(until){
   if(!Number.isSafeInteger(until)||until<0)throw fail(400,'Invalid master OFF deadline');
   put('masterOffUntil',until);put('aiHomeAppliedV2',null);
   if(masterOffActive()){cancelAiPending();enqueue('power',{on:false},null,'master-off');}
   return {ok:true,active:masterOffActive()};
 }
'''
assert 'db.db.prepare(' not in helper
replace(" function garbageCollect(){",helper+"\n function garbageCollect(){")
replace("const protectedSha=new Set([slot().active_sha,slot().pending_sha].filter(Boolean));","""const protectedSha=new Set([slot().active_sha,slot().pending_sha,get('desired',{})?.visual?.payload?.sha256,get('aiHomeManualSnapshotV2',null)?.desired?.visual?.payload?.sha256,...(aiAuthority().plans||[]).map(p=>p.assetSha),...(get('aiHomeStagedV2',[])||[]).filter(x=>x.until>now()).map(x=>x.sha)].filter(Boolean));""")
replace(" function enqueue(action,payload={},idempotency=null,source='manual'){",""" function enqueue(action,payload={},idempotency=null,source='manual'){
  if(aiAuthority().enabled&&!['ai-home','master-off'].includes(source)&&['asset','effect','nativePlay','sequenceStart','sequenceStop','assetStop','power','brightness'].includes(action)){
    if(!(source==='manual'&&action==='power'&&(payload?.on??payload?.value)===false))throw fail(409,'AI Home controls the curtain; disable AI Home to change its animation');
  }""")
replace("const pinned=(source==='schedule'||source==='recovery')&&schedules().some(s=>s.enabled&&s.action==='asset'&&s.payload.sha256===payload.sha256);","const pinned=((source==='schedule'||source==='recovery')&&schedules().some(s=>s.enabled&&s.action==='asset'&&s.payload.sha256===payload.sha256))||(source==='ai-home'&&aiAuthority().plans.some(p=>p.assetSha===payload.sha256));")
replace(" function tick(){\n  // Eufy"," function tick(){\n  if(masterOffActive())return;\n  if(aiAuthority().enabled){aiHomeTick();return;}\n  // Eufy")
replace('(local?" AND source=\'manual\'":"")','(local&&!aiAuthority().enabled?" AND source=\'manual\'":"")')
# Retain AI assets on Oracle: they may be used across multiple nights.
replace("SELECT state,action,payload FROM curtain_commands WHERE id=?","SELECT state,action,payload,source FROM curtain_commands WHERE id=?")
replace("if(old.action==='asset'&&ack.state==='applied'&&result.bleTransmitted===true&&","if(old.action==='asset'&&old.source!=='ai-home'&&ack.state==='applied'&&result.bleTransmitted===true&&")
replace("return {status,manualHoldActive,","return {stageAiAsset,setAiHomeAuthority,aiHomePlayback,masterOffActive,setMasterOffUntil,status,manualHoldActive,")
f.write_text(s)
print("CURTAIN_AI_AUTHORITY_REPLAY_WRITTEN")
