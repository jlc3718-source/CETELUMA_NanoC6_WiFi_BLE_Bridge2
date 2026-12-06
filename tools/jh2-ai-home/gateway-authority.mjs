import {createAutonomous,allowedCurtainPlan} from './ai_home_autonomous.mjs';
import {makeContexts,makeAssetPreparer} from './ai_home_gateway_adapter.mjs';
import {createVisionReview,preferredPlanningModel,gemmaRequest} from './ai_home_vision_review.mjs';
import {createLocalAI} from './local_ai.mjs';

export function createGatewayAuthority({db,meta,put,config,location,relay,upstream,importPack,packs}){
 const key='aiHomeAuthorityV2';
 const fallback=createLocalAI({url:'http://127.0.0.1:11434'});
 const gemma=createLocalAI({url:'http://127.0.0.1:11434',model:'gemma4:12b',request:gemmaRequest});
 const primary=()=>preferredPlanningModel()==='gemma4:12b'?gemma:fallback;
 const model={get model(){return preferredPlanningModel()},status:async()=>primary().status(),completion:async input=>primary().completion(input),art:async input=>primary().art(input)};
 const vision=createVisionReview({db});
 const prepare=makeAssetPreparer({db,relay,importPack,packs,vision});
 const director=createAutonomous({
  read:()=>meta(key,null),write:s=>put(key,s),
  context:async()=>makeContexts({cfg:await config(),now:new Date(),location,previous:meta(key,null)?.plans?.at(-1)?.theme}),
  prepare,model,
  planAllowed:p=>allowedCurtainPlan(p)&&!(p.sourceHashes||[]).some(sha=>db.prepare('SELECT 1 FROM curtain_factory_gifs WHERE effect_id>50 AND sha256=? LIMIT 1').get(sha)),
  publish:async s=>{
   const body={enabled:s.enabled,revision:s.revision,holdUntil:s.holdUntil||0,plans:s.plans.map(p=>({night:p.night,start:p.start,end:p.end,assetSha:p.assetSha,scene:p.scene,theme:p.theme}))};
   // Local relay and core both acknowledge the same persisted authority.
   // Disabling cancels curtain commands immediately, before network I/O.
   relay.setAiHomeAuthority(body);
   const r=await upstream('/api/ai-home-authority','POST',body,'ai-home-authority');
   if(r?.ok!==true||r.revision!==s.revision)throw Error('Lighting scheduler did not acknowledge AI authority');
  }
 });
 let ticking=false;
 const status=async()=>{
  const s=await director.status(),r=relay.aiHomePlayback();
  let core=null;try{core=await upstream('/api/ai-home-authority')}catch{}
  return {...s,plans:s.plans.map(p=>({...p,visionLabels:(p.sourceHashes||[]).map(sha=>vision.lookup(sha)).filter(Boolean).map(({label,holiday,confidence,confirmed,review})=>({label,holiday,confidence,confirmed,review}))})),vision:vision.status(),curtain:r,core,authorityReady:core?.ok===true,authoritySynced:core?.revision===s.revision&&core?.enabled===s.enabled};
 };
 return {scan:async()=>{if(ticking)return;ticking=true;try{await vision.tick()}catch(e){console.error('[AI-HOME-VISION-TICK]',e.message)}finally{ticking=false}},tick:async()=>{if(ticking)return;ticking=true;try{await director.tick()}catch(e){console.error('[AI-HOME-DIRECTOR-TICK]',e.message)}try{await vision.tick()}catch(e){console.error('[AI-HOME-VISION-TICK]',e.message)}finally{ticking=false}},enabled:()=>meta(key,null)?.enabled===true,async dispatch(op,input){
  if(op==='status')return status();
  if(op==='enable'){await director.enable(input?.enabled);return status()}
  if(op==='stop'){await director.stop();return status()}
  if(op==='vision-review'){vision.review(input);if(input.action==='reject'||input.action==='correct'){const p=director.publicState().plans.filter(p=>p.end>Date.now()&&(p.sourceHashes||[]).includes(input.sha));for(const night of p)try{await director.regenerate(night.night)}catch{}}return status()}
  if(op==='regenerate'){await director.regenerate(input?.night);return status()}
  throw Object.assign(Error('AI Home requires no manual creative inputs'),{status:400});
 }};
}
