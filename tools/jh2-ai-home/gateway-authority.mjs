import {createAutonomous} from './ai_home_autonomous.mjs';
import {makeContexts,makeAssetPreparer} from './ai_home_gateway_adapter.mjs';
import {createLocalAI} from './local_ai.mjs';

export function createGatewayAuthority({db,meta,put,config,location,relay,upstream,importPack,packs}){
 const key='aiHomeAuthorityV2';
 const model=createLocalAI({url:'http://127.0.0.1:11434'});
 const prepare=makeAssetPreparer({db,relay,importPack,packs});
 const director=createAutonomous({
  read:()=>meta(key,null),write:s=>put(key,s),
  context:async()=>makeContexts({cfg:await config(),now:new Date(),location,previous:meta(key,null)?.plans?.at(-1)?.theme}),
  prepare,model,
  publish:async s=>{
   const body={enabled:s.enabled,revision:s.revision,holdUntil:s.holdUntil||0,plans:s.plans.map(p=>({night:p.night,start:p.start,end:p.end,assetSha:p.assetSha,scene:p.scene,theme:p.theme}))};
   // Local relay and core both acknowledge the same persisted authority.
   // Disabling cancels curtain commands immediately, before network I/O.
   relay.setAiHomeAuthority(body);
   const r=await upstream('/api/ai-home-authority','POST',body,'ai-home-authority');
   if(r?.ok!==true||r.revision!==s.revision)throw Error('Lighting scheduler did not acknowledge AI authority');
  }
 });
 const status=async()=>{
  const s=await director.status(),r=relay.aiHomePlayback();
  let core=null;try{core=await upstream('/api/ai-home-authority')}catch{}
  return {...s,curtain:r,core,authorityReady:core?.ok===true,authoritySynced:core?.revision===s.revision&&core?.enabled===s.enabled};
 };
 return {tick:director.tick,enabled:()=>meta(key,null)?.enabled===true,async dispatch(op,input){
  if(op==='status')return status();
  if(op==='enable'){await director.enable(input?.enabled);return status()}
  if(op==='stop'){await director.stop();return status()}
  if(op==='regenerate'){await director.regenerate(input?.night);return status()}
  throw Object.assign(Error('AI Home requires no manual creative inputs'),{status:400});
 }};
}
