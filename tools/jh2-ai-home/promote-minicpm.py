import os,pathlib,re,sys
from urllib.parse import urlsplit
root=pathlib.Path(sys.argv[1]); repo=pathlib.Path(sys.argv[2])
MODEL='minicpm-v4.6:1b'
AI_URL=os.environ.get('JH2_AI_BRIDGE_URL','')
u=urlsplit(AI_URL)
if u.scheme!='http' or not u.hostname or not u.port or u.path or u.query or u.fragment:
    raise RuntimeError('A private HTTP bridge URL is required')
def read(name): return (root/name).read_text()
def save(name,s): (root/name).write_text(s)
def replace(s,a,b,name):
    if s.count(a)!=1: raise RuntimeError(f'{name}: expected one anchor {a[:100]}')
    return s.replace(a,b,1)
def regex_replace(s,pattern,value,name):
    out,n=re.subn(pattern,lambda _:value,s,count=1,flags=re.M)
    if n!=1: raise RuntimeError(f'{name}: expected one route anchor; found {n}')
    return out
# Install the latest reconciler, preserving reviewed rows and migrating reliable saved evidence.
v=(repo/'minicpm-autonomous-review.mjs').read_text()
old_guard="if(url.protocol!=='http:'||url.hostname!=='172.18.0.1'||url.port!=='11434')throw Error('MiniCPM endpoint must use the private JH2 bridge');"
new_guard="if(url.protocol!=='http:'||url.hostname!=='"+u.hostname+"'||url.port!=='"+str(u.port)+"')throw Error('MiniCPM endpoint must use the private JH2 bridge');"
v=replace(v,old_guard,new_guard,'MiniCPM bridge allowlist')
v=replace(v,"new URL('http://127.0.0.1:11434/api/generate')","new URL('"+AI_URL+"/api/generate')",'MiniCPM image endpoint')
save('ai_home_vision_review.mjs',v)
# Limit nightly planning to two dates; the gateway task lock serializes planning and image review.
n='ai_home_autonomous.mjs'; s=read(n)
s=replace(s,'window=contexts.slice(0,7)','window=contexts.slice(0,2)',n+' plan horizon')
s=replace(s,"status:'Seven-day shows ready'","status:'Two-day plan ready'",n+' status')
s=replace(s,'cs.slice(0,7).some(c=>c.night===night)','cs.slice(0,2).some(c=>c.night===night)',n+' regeneration horizon')
s=replace(s,'Select one of the upcoming seven nights','Select one of the upcoming two nights',n+' regeneration message')
save(n,s)
# Allow saved still images while retaining the existing animation decoder.
n='ai_home_autonomous.mjs'; s=read(n)
s=replace(s,'export function decodeGif40(input,maxFrames=12){','export function decodeGif40(input,maxFrames=12,allowStill=false){',n)
s=replace(s,'if(!terminated||frames.length<2)','if(!terminated||frames.length<(allowStill?1:2))',n)
save(n,s)
# Route all planning and vision requests through the same private model endpoint.
n='ai_home_gateway_authority.mjs'; s=read(n)
s=s.replace('gemma4:12b',MODEL)
pat=r"const primary=\(\)=>createLocalAI\(\{url:process\.env\.JH2_LOCAL_AI_URL\|\|'[^']+',model:preferredPlanningModel\(\),request:gemmaRequest\}\);"
replacement="const primary=()=>createLocalAI({url:'"+AI_URL+"',model:preferredPlanningModel(),request:gemmaRequest});"
s=regex_replace(s,pat,replacement,n)
old_tick="return {tick:async()=>{const review=vision.tick().catch(e=>console.error('[AI-HOME-VISION-TICK]',e.message));if(ticking){await review;return;}ticking=true;try{await director.tick();}catch(e){console.error('[AI-HOME-DIRECTOR-TICK]',e.message);}finally{ticking=false;}await review;},enabled:()=>meta(key,null)?.enabled===true,async dispatch(op,input){"
new_tick="return {scan:async()=>{if(ticking)return;ticking=true;try{await vision.tick()}catch(e){console.error('[AI-HOME-VISION-TICK]',e.message)}finally{ticking=false}},tick:async()=>{if(ticking)return;ticking=true;try{await director.tick()}catch(e){console.error('[AI-HOME-DIRECTOR-TICK]',e.message)}try{await vision.tick()}catch(e){console.error('[AI-HOME-VISION-TICK]',e.message)}finally{ticking=false}},enabled:()=>meta(key,null)?.enabled===true,async dispatch(op,input){"
s=replace(s,old_tick,new_tick,n+' single-task gateway')

save(n,s)
n='local_ai.mjs'; s=read(n)
s=regex_replace(s,r"url=process\.env\.JH2_LOCAL_AI_URL\|\|'[^']+'","url='"+AI_URL+"'",n+' URL')
s=regex_replace(s,r"model=process\.env\.JH2_LOCAL_AI_MODEL\|\|'[^']+'","model='"+MODEL+"'",n+' model')
save(n,s)
n='server.mjs'; s=read(n)
s=replace(s,'import {createGatewayAuthority} from "./ai_home_gateway_authority.mjs";',
          'import {createGatewayAuthority} from "./ai_home_gateway_authority.mjs";\nimport {gemmaRequest as jh2PrimaryInference} from "./ai_home_vision_review.mjs";',n)
server_line='const localAI=createLocalAI({url:"'+AI_URL+'",model:"'+MODEL+'",request:jh2PrimaryInference});'
s=regex_replace(s,r'^const localAI=createLocalAI\([^\n]+\);$',server_line,n)
# The health panel must query MiniCPM on the private AI host, not web-container loopback.
old_ps="fetch('http://127.0.0.1:11434/api/ps'"
new_ps="fetch('"+AI_URL+"/api/ps'"
if old_ps in s:
    s=replace(s,old_ps,new_ps,n+' system-health model process endpoint')
elif 'path==="/api/system-health"' in s and new_ps not in s:
    raise RuntimeError('System-health model process probe did not match the deployed source')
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
print('Staged MiniCPM v7, isolated bridge route, integrated AI Home UI and background library reconciliation.')
,server_line,n)
# Query MiniCPM on its private host from the system-health panel; loopback belongs to the web container.
old_ps="fetch('http://127.0.0.1:11434/api/ps'"
new_ps="fetch('"+AI_URL+"/api/ps'"
if old_ps in s:
    s=replace(s,old_ps,new_ps,n+' system-health model process endpoint')
elif 'path==="/api/system-health"' in s and new_ps not in s:
    raise RuntimeError('System-health model process probe did not match the deployed source')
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
print('Staged MiniCPM v7, isolated bridge route, integrated AI Home UI and background library reconciliation.')
