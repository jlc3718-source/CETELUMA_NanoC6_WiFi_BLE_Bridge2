import os,pathlib,re,sys
from urllib.parse import urlsplit
root=pathlib.Path(sys.argv[1]); repo=pathlib.Path(sys.argv[2])
MODEL='ahmadwaqar/smolvlm2-256m-video:q8_0'
AI_URL=os.environ.get('JH2_AI_BRIDGE_URL','')
u=urlsplit(AI_URL)
if u.scheme!='http' or not u.hostname or not u.port or u.path or u.query or u.fragment:
    raise RuntimeError('A private HTTP bridge URL is required')
def read(name): return (root/name).read_text()
def save(name,s): (root/name).write_text(s)
def replace(s,a,b,name):
    if s.count(a)!=1: raise RuntimeError(f'{name}: expected one anchor {a[:100]}')
    return s.replace(a,b,1)
def replace_or_current(s,a,b,name):
    if s.count(a)==1: return s.replace(a,b,1)
    if s.count(a)==0 and s.count(b)==1: return s
    raise RuntimeError(f'{name}: expected exactly one old or current anchor')
def regex_replace(s,pattern,value,name):
    out,n=re.subn(pattern,lambda _:value,s,count=1,flags=re.M)
    if n!=1: raise RuntimeError(f'{name}: expected one route anchor; found {n}')
    return out
# Install the latest reconciler, preserving reviewed rows and migrating reliable saved evidence.
v=(repo/'minicpm-autonomous-review.mjs').read_text()
old_guard="if(url.protocol!=='http:'||url.hostname!=='172.18.0.1'||url.port!=='11434')throw Error('SmolVLM2 endpoint must use the private JH2 bridge');"
new_guard="if(url.protocol!=='http:'||url.hostname!=='"+u.hostname+"'||url.port!=='"+str(u.port)+"')throw Error('SmolVLM2 endpoint must use the private JH2 bridge');"
v=replace(v,old_guard,new_guard,'SmolVLM2 bridge allowlist')
v=replace(v,"new URL('http://127.0.0.1:11434/api/chat')","new URL('"+AI_URL+"/api/chat')",'SmolVLM2 image endpoint')
save('ai_home_vision_review.mjs',v)
# Limit nightly planning to two dates; the gateway task lock serializes planning and image review.
n='ai_home_autonomous.mjs'; s=read(n)
s=replace_or_current(s,'window=contexts.slice(0,7)','window=contexts.slice(0,2)',n+' plan horizon')
s=replace_or_current(s,"status:'Seven-day shows ready'","status:'Two-day plan ready'",n+' status')
s=replace_or_current(s,'cs.slice(0,7).some(c=>c.night===night)','cs.slice(0,2).some(c=>c.night===night)',n+' regeneration horizon')
s=replace_or_current(s,'Select one of the upcoming seven nights','Select one of the upcoming two nights',n+' regeneration message')
save(n,s)
# Allow saved still images while retaining the existing animation decoder.
n='ai_home_autonomous.mjs'; s=read(n)
s=replace_or_current(s,'export function decodeGif40(input,maxFrames=12){','export function decodeGif40(input,maxFrames=12,allowStill=false){',n)
s=replace_or_current(s,'if(!terminated||frames.length<2)','if(!terminated||frames.length<(allowStill?1:2))',n)
save(n,s)
# Route all planning and vision requests through the same private model endpoint.
n='ai_home_gateway_authority.mjs'; s=read(n)
s=s.replace('gemma4:12b',MODEL)
pat=r"const primary=\(\)=>createLocalAI\(\{url:process\.env\.JH2_LOCAL_AI_URL\|\|'[^']+',model:preferredPlanningModel\(\),request:gemmaRequest\}\);"
replacement="const primary=()=>createLocalAI({url:'"+AI_URL+"',model:preferredPlanningModel(),request:gemmaRequest});"
if replacement not in s: s=regex_replace(s,pat,replacement,n)
old_tick="return {tick:async()=>{const review=vision.tick().catch(e=>console.error('[AI-HOME-VISION-TICK]',e.message));if(ticking){await review;return;}ticking=true;try{await director.tick();}catch(e){console.error('[AI-HOME-DIRECTOR-TICK]',e.message);}finally{ticking=false;}await review;},enabled:()=>meta(key,null)?.enabled===true,async dispatch(op,input){"
new_tick="return {scan:async()=>{if(ticking)return;ticking=true;try{await vision.tick()}catch(e){console.error('[AI-HOME-VISION-TICK]',e.message)}finally{ticking=false}},tick:async()=>{if(ticking)return;ticking=true;try{await director.tick()}catch(e){console.error('[AI-HOME-DIRECTOR-TICK]',e.message)}try{await vision.tick()}catch(e){console.error('[AI-HOME-VISION-TICK]',e.message)}finally{ticking=false}},enabled:()=>meta(key,null)?.enabled===true,async dispatch(op,input){"
if new_tick not in s: s=replace(s,old_tick,new_tick,n+' single-task gateway')

save(n,s)
n='local_ai.mjs'; s=read(n)
if "url='"+AI_URL+"'" not in s:
    s=regex_replace(s,r"url=process\.env\.JH2_LOCAL_AI_URL\|\|'[^']+'","url='"+AI_URL+"'",n+' URL')
if "model='"+MODEL+"'" not in s and 'model:"'+MODEL+'"' not in s:
    pat=r"(model\s*[:=]\s*)(?:process\.env\.JH2_LOCAL_AI_MODEL\s*\|\|\s*)?(['\"])[^'\"\r\n]+\2"
    s,count=re.subn(pat,lambda m:m.group(1)+m.group(2)+MODEL+m.group(2),s,count=1)
    if count!=1: raise RuntimeError(n+' model: expected one model default; found '+str(count))
save(n,s)
n='server.mjs'; s=read(n)
if 'import {gemmaRequest as jh2PrimaryInference}' not in s:
    s=replace(s,'import {createGatewayAuthority} from "./ai_home_gateway_authority.mjs";',
              'import {createGatewayAuthority} from "./ai_home_gateway_authority.mjs";\nimport {gemmaRequest as jh2PrimaryInference} from "./ai_home_vision_review.mjs";',n)
server_line='const localAI=createLocalAI({url:"'+AI_URL+'",model:"'+MODEL+'",request:jh2PrimaryInference});'
s=regex_replace(s,r'^const localAI=createLocalAI\([^\n]+\);$',server_line,n)
# The health panel must query SmolVLM2 on the private AI host, not web-container loopback.
health_start=s.find('if(path==="/api/system-health"')
health_end=s.find('if(!path.startsWith("/api/"))',health_start)
if health_start<0 or health_end<=health_start: raise RuntimeError('System-health handler boundary not found')
health=s[health_start:health_end]
marker='return send(res,200,{ok:true,at:Date.now(),oracle:'
if 'residentModels' not in health:
    if health.count(marker)!=1: raise RuntimeError('System-health response anchor not found exactly once')
    ps_probe="try{const r=await fetch('"+AI_URL+"/api/ps',{signal:AbortSignal.timeout(2500)});if(r.ok){const j=await r.json();if(Array.isArray(j.models)){ai.residentModels=j.models.map(m=>({name:String(m.name||m.model||'').slice(0,100),size:Number.isFinite(m.size)&&m.size>=0?m.size:0}));ai.residentBytes=ai.residentModels.reduce((n,m)=>n+m.size,0);}}}catch{} "
    health=health.replace(marker,ps_probe+marker,1)
    s=s[:health_start]+health+s[health_end:]
if "residentModels" not in s: raise RuntimeError('System-health model inventory fields were not staged')
if 'miniCPMLibraryScan' not in s:
    s=replace(s,'scheduleOffGuardTimer.unref?.();',
              'scheduleOffGuardTimer.unref?.();\nconst miniCPMLibraryScan=setInterval(()=>void jh2AiHome().scan().catch(e=>console.error("[AI-HOME-VISION]",e.message)),2000);miniCPMLibraryScan.unref();',n)
s=s.replace('analyzed:num(v.analyzed),total:num(v.total)',
            'analyzed:num(v.scanned??v.analyzed),visionAnalyzed:num(v.visionAnalyzed),total:num(v.total)')
save(n,s)
# Replace only the active AI Home panel and its AI-only client script.
save('web/ai-home.js',(repo/'active-ai-home.js').read_text())
n='web/anderson_home.html'; page=read(n)
start='<section class="page" data-page="ai-home">'
end='  <section class="page" data-page="settings">'
if page.count(start)!=1 or page.count(end)!=1: raise RuntimeError('AI Home page boundaries changed')
i=page.index(start); j=page.index(end,i)
if j<=i: raise RuntimeError('Invalid AI Home section boundaries')
section=(repo/'active-ai-home-section.html').read_text().lstrip().rstrip()
page=page[:i]+section+'\n'+page[j:]
page=re.sub(r'(?m)^[ \t]*[.#][^\r\n{}]*\b(?:aihStop|aihToggle)\b[^\r\n{}]*\{[^{}\r\n]*\}[ \t]*\r?\n?', '', page)
for token in ('aihStop','aihToggle'):
    at=page.find(token)
    if at>=0:
        line=page.count('\n',0,at)+1
        excerpt=page.splitlines()[line-1].strip()
        raise RuntimeError(f'Old AI Home control remains after replacement: {token} at HTML line {line}: {excerpt}')
save(n,page)
for n in ['server.mjs','ai_home_gateway_authority.mjs','ai_home_vision_review.mjs','local_ai.mjs']:
    if 'gemma4:12b' in read(n): raise RuntimeError('Old model remains selected in '+n)
print('Staged SmolVLM2 v7, isolated bridge route, integrated AI Home UI and background library reconciliation.')
