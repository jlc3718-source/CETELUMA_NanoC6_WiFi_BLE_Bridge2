#!/usr/bin/env python3
"""Restore the GitHub-tracked AI Home gateway interface on the isolated AMD candidate.
No live device, external AI, credentials, or database mutation during build."""
import pathlib,sys
root=pathlib.Path(sys.argv[1]); src=pathlib.Path(sys.argv[2])
f=root/'server.mjs'; s=f.read_text()
def change(a,b):
 global s
 assert s.count(a)==1,'Gateway anchor: '+a[:100]
 s=s.replace(a,b,1)
change('import {createCurtainBridge} from "./curtain_bridge.mjs";','''import {createCurtainBridge} from "./curtain_bridge.mjs";
import {createGatewayAuthority} from "./ai_home_gateway_authority.mjs";
import {createLicensedPackImporter} from "./ai_home_gateway_adapter.mjs";
import {createCurtainLibrary} from "./curtain_library.mjs";
import {homedir,totalmem,freemem,loadavg,cpus,uptime} from "node:os";
import {statfsSync} from "node:fs";''')
# Reuse existing auth and origin check; do not introduce an anonymous control route.
anchor='  if(!path.startsWith("/api/"))return authenticatedRead(req,res,path);'
assert s.index('if(!isSession(req))')<s.index(anchor)
assert s.index('req.headers["sec-fetch-site"]==="cross-site"')<s.index(anchor)
change(anchor,'''  if(path==="/api/curtain/library"&&method==="GET")return send(res,200,jh2Library().list(url.searchParams));
  if(path==="/api/curtain/library/preview"&&method==="GET"){
    const a=jh2Library().preview(url.searchParams.get("id"),url.searchParams.get("library"));
    res.writeHead(200,{"content-type":a.mime,"content-length":a.bytes.length,"cache-control":"private, max-age=300","x-content-type-options":"nosniff"});return res.end(a.bytes);
  }
  if(path==="/api/curtain/library/play"&&method==="POST")return send(res,202,jh2Library().play(await input(req)));
  if(path==="/ai-home"&&method==="GET"){res.writeHead(302,{location:"./#ai-home","cache-control":"no-store"});return res.end();}
  if(path==="/api/ai-home"&&method==="POST"){
    const body=await input(req);
    if(!["status","enable","stop","regenerate","vision-review"].includes(body.op))throw fail(400,"Unknown AI Home operation");
    return send(res,200,await jh2AiHome().dispatch(body.op,body.input||{}));
  }
  if(path==="/api/system-health"&&method==="GET"){
    const disk=statfsSync(dataDir),c=curtainRelay.status();
    let ai={error:true};try{
      const a=await jh2AiHome().dispatch("status",{});
      const v=a.vision||{};
      ai={model:a.model,modelReady:a.modelReady,enabled:a.enabled,preparedNights:a.plans?.length,analyzed:v.analyzed,total:v.total,confirmed:v.confirmed,automatic:v.automatic,pending:v.pending,busy:v.busy};
    }catch{}
    return send(res,200,{ok:true,at:Date.now(),oracle:{memoryTotalBytes:totalmem(),memoryAvailableBytes:freemem(),memoryUsedBytes:totalmem()-freemem(),load1m:loadavg()[0],cores:cpus().length,uptimeSeconds:uptime(),diskAvailableBytes:disk.bavail*disk.bsize,processRssBytes:process.memoryUsage().rss},ai,curtainNano:{online:c.online,connected:c.curtain?.connected,firmware:c.firmware,queued:c.queued}});
  }
'''+anchor)
change('"curtain_remote.js"]);','"curtain_remote.js","ai-home.js","curtain-library.js"]);')
# Use the original gateway's configuration read without replaying obsolete
# one-time Halloween seeds. The replacement pack importer uses the existing
# source-controlled bounded licensed-art downloader and retains attribution.
change('async function route(req,res){','''let jh2AiHomeInstance,jh2LibraryInstance;
const jh2Library=()=>jh2LibraryInstance??=createCurtainLibrary({db,relay:curtainRelay,enabled:jh2AiEnabled});
const jh2AiEnabled=()=>meta("aiHomeAuthorityV2",null)?.enabled===true;
const jh2AiHome=()=>jh2AiHomeInstance??=createGatewayAuthority({
  db,meta,put,config:async()=>{const r=await upstream("/api/calendar");if(!r.calendar)throw fail(503,"Oracle calendar not initialized");return r.calendar;},
  location:nightLocation,relay:curtainRelay,upstream,
  ...createLicensedPackImporter({db})
});
async function route(req,res){''')
change('  if(method==="POST"&&path==="/api/tonight-options"){','''  if(method==="POST"&&path==="/api/tonight-options"){
    if(jh2AiEnabled())throw fail(409,"AI Home selects tonight’s show automatically");''')
change('const body=await input(req),target=targetNames[meta("target",0)]||"All";','''const body=await input(req),target=targetNames[meta("target",0)]||"All";
    if(jh2AiEnabled()){
      if(body.power===false&&(body.master===true||target==="All")){
        await jh2AiHome().dispatch("stop",{});
        return send(res,200,{ok:true,masterOff:true});
      }
      throw fail(409,"AI Home is enabled; disable it to use manual lighting controls");
    }''')
# Candidate must never run live autonomous jobs until later acceptance.
change('http.createServer((req,res)=>route(req,res).catch(e=>{','''if(process.env.JH2_ENABLE_AI_RECOVERY_TICK==="1"){
  const timer=setInterval(()=>void jh2AiHome().tick().catch(e=>console.error("[AI Home]",e.message)),60000);timer.unref();
}
http.createServer((req,res)=>route(req,res).catch(e=>{''')
f.write_text(s)
(root/'curtain_library.mjs').write_text((src/'curtain-library.mjs').read_text())
(root/'web/curtain-library.js').write_text((src/'curtain-library.js').read_text())
html=root/'web/anderson_home.html';markup=html.read_text()
assert markup.count('</body>')==1
html.write_text(markup.replace('</body>','<script src="curtain-library.js"></script>\n</body>',1))
# Restore the user-selected MiniCPM adapter instead of the earlier Gemma implementation.
v=(src/'minicpm-vision-review.mjs').read_text()
v=v.replace("const GEMMA='minicpm-v4.6:1b';","const GEMMA='minicpm-v4.6:1b';\nconst privateEndpoint=new URL(process.env.JH2_LOCAL_AI_URL||'http://10.0.0.49:11434');")
old="if(url.protocol!=='http:'||!['127.0.0.1','localhost'].includes(url.hostname)||url.port!=='11434')"
new="if(url.protocol!=='http:'||url.origin!==privateEndpoint.origin||!['10.0.0.49','127.0.0.1'].includes(url.hostname)||url.port!=='11434'||url.username||url.password)"
assert v.count(old)==1
v=v.replace(old,new,1).replace("new URL('http://127.0.0.1:11434/api/generate')","new URL('/api/generate',privateEndpoint)")
(root/'ai_home_vision_review.mjs').write_text(v)
f=root/'ai_home_gateway_authority.mjs';s=f.read_text()
a=s.index(" const fallback=createLocalAI("); b=s.index(" const model={",a)
s=s[:a]+""" const primary=()=>createLocalAI({url:process.env.JH2_LOCAL_AI_URL||'http://10.0.0.49:11434',model:preferredPlanningModel(),request:gemmaRequest});
"""+s[b:]
f.write_text(s)
print('GATEWAY_AUTHENTICATED_ROUTE_REPLAY_WRITTEN')
