(()=>{
'use strict';
const by=id=>document.getElementById(id);
const put=(el,value)=>{if(el)el.textContent=String(value??'')};
const make=(tag,cls,value)=>{const n=document.createElement(tag);if(cls)n.className=cls;if(value!==undefined)put(n,value);return n};
const page=()=>document.querySelector('.page[data-page="ai-home"]');
let state=null,busy=false,loading=false,lastCurtain='',lastExterior='',lastPlans='',lastReview='',healthBusy=false,healthData=null,mutationEpoch=0,reviewEditing=false;
async function api(op,input={}){
 const r=await fetch('./api/ai-home',{method:'POST',headers:{'Content-Type':'application/json'},credentials:'same-origin',cache:'no-store',body:JSON.stringify({op,input})});
 const j=await r.json();if(!r.ok||j.error)throw Error(j.error||'AI Home is unavailable');return j;
}
const time=x=>new Date(x).toLocaleTimeString([],{hour:'numeric',minute:'2-digit'});
const dateLabel=x=>new Date(x+'T12:00:00').toLocaleDateString([],{weekday:'long',month:'short',day:'numeric'});
const validImage=x=>/^data:image\/png;base64,[A-Za-z0-9+/=]+$/.test(x||'');
function animateImage(img,frames,delays){
 if(!frames.length)return;
 let i=0;
 const next=()=>{if(!img.isConnected)return;i=(i+1)%frames.length;img.src=frames[i];setTimeout(next,Math.max(100,Number(delays?.[i])||180))};
 setTimeout(next,Math.max(100,Number(delays?.[0])||180));
}
function addSwatches(host,colors){
 const valid=(Array.isArray(colors)?colors:[]).filter(c=>/^#[0-9a-f]{6}$/i.test(c||'')).slice(0,16);
 if(!valid.length)return;
 const row=make('div','ai2Swatches');
 row.setAttribute('aria-label','Planned lighting colors');
 for(const color of valid){const dot=make('span','');dot.style.background=color;dot.title=color;row.append(dot)}
 host.append(row);
}
function setMaster(s){
 const b=by('ai2Master');if(!b)return;
 const known=typeof s?.enabled==='boolean',on=known&&s.enabled;
 b.textContent=known?(on?'ON · AI control':'OFF · Jason Home 2 control'):'Checking AI control…';
 b.classList.toggle('isOn',on);b.classList.toggle('isOff',known&&!on);
 b.disabled=busy||!known||(!s.authorityReady&&!on);
 b.setAttribute('aria-checked',String(on));b.setAttribute('aria-busy',String(busy));
 b.title=on?'AI exclusively controls scheduled lighting and curtain shows. Tap to restore Jason Home 2 control.':'Jason Home 2 control is active. Tap to enable exclusive AI control.';
 const badge=by('ai2Badge');if(badge){put(badge,on?'AI CONTROL ON':'AI CONTROL OFF');badge.classList.toggle('isOn',on);badge.classList.toggle('isOff',known&&!on)}
 put(by('ai2ControlDescription'),on?'AI has exclusive control. Switching OFF returns control to the original Jason Home 2 scheduler immediately.':'The original Jason Home 2 scheduler controls devices. AI keeps preparing the two-night plan.');
}
function dateForNow(s){
 const now=Date.now(),calendar=s.calendar||[];
 const stamp=x=>{const n=Number(x);return Number.isFinite(n)&&n>0?n:Date.parse(x)};
 return calendar.find(d=>stamp(d.start)<=now&&now<stamp(d.end))||calendar[0]||null;
}
function renderCurtain(s){
 const host=by('ai2Curtain');if(!host)return;
 const c=s.curtain||{},plans=s.plans||[];
 const p=plans.find(x=>x.assetSha===c.sha256&&x.night===c.night)||plans.find(x=>x.night===c.night);
 const delivered=!!(c.active&&c.online&&c.connected&&c.commandState==='applied'&&c.bleTransmitted===true);
 const frames=delivered?(p?.animationPreview||[]).filter(validImage):[];
 const key=JSON.stringify([c.phase,c.sha256,c.night,c.active,c.online,c.connected,c.commandState,c.bleTransmitted,c.physicalPlaybackConfirmed,p?.artwork,frames.length]);
 if(key===lastCurtain&&host.childNodes.length)return;
 lastCurtain=key;host.replaceChildren();
 const copy=make('div','ai2Copy');
 copy.append(make('h3','', 'Curtain'),make('p','ai2Sub',!s.enabled?'Original Jason Home 2 control':!c.active?'No AI curtain animation is scheduled right now':!delivered?'Waiting for device delivery acknowledgment':p?.artwork||'AI curtain animation'));
 const ack=c.physicalPlaybackConfirmed?'Controller playback confirmed':c.bleTransmitted?'Bluetooth delivery acknowledged · no camera feed':c.connected?'Controller connected · awaiting delivery':(c.phase||'Checking curtain status');
 copy.append(make('p','ai2StatusText',ack));
 const row=make('div','ai2MediaRow');row.append(copy);
 if(frames.length){const img=make('img','ai2Preview');img.src=frames[0];img.alt='Preview of the acknowledged curtain animation';animateImage(img,frames,p.animationDelays);row.append(img)}
 host.append(row);
}
function currentExteriorPlan(s){
 const d=dateForNow(s),night=d?.night||s.curtain?.night;
 return (s.plans||[]).find(p=>p.night===night)||null;
}
function renderExterior(s){
 const host=by('ai2Exterior');if(!host)return;
 const core=s.core||{},p=currentExteriorPlan(s),active=core.active===true;
 const liveColors=core.layout||core.colors||core.palette;
 const palette=Array.isArray(liveColors)&&liveColors.length?liveColors:(s.enabled&&active?(p?.layout||p?.colors):[]);
 const owner=s.enabled?'AI scheduler':'Original Jason Home 2 scheduler';
 const currentTitle=core.name||core.scene||core.effect||p?.theme||'Exterior lighting';
 const status=active?owner+' reports an active lighting scene':owner+' is waiting for its scheduled window';
 const effect=[core.effect||p?.effect,core.pattern||p?.pattern,Number.isFinite(Number(core.speed??p?.speed))?'speed '+(core.speed??p.speed)+'%':null].filter(Boolean).join(' · ');
 const key=JSON.stringify([s.enabled,core,active,p?.night,p?.theme,p?.effect,p?.pattern,p?.speed,palette]);
 if(key===lastExterior&&host.childNodes.length)return;
 host.replaceChildren();
 const copy=make('div','ai2Copy');
 copy.append(make('h3','', 'Exterior lights'),make('p','ai2Sub',active?currentTitle:(s.enabled?'No AI exterior scene is playing right now':'Original exterior schedule is in control')),make('p','ai2StatusText',status));
 if(effect)copy.append(make('p','ai2StatusText',effect));
 const row=make('div','ai2MediaRow');row.append(copy);
 const validPalette=(Array.isArray(palette)?palette:[]).filter(c=>/^#[0-9a-f]{6}$/i.test(c||''));
 if(validPalette.length){const sw=make('div','ai2Swatches');sw.setAttribute('aria-label','Current exterior lighting palette');for(const color of validPalette.slice(0,16)){const dot=make('span','');dot.style.background=color;dot.title=color;sw.append(dot)}row.append(sw)}
 else if(s.enabled&&active&&p?.preview&&validImage(p.preview)){const img=make('img','ai2Preview');img.src=p.preview;img.alt='Still preview of the active exterior scene';row.append(img)}
 host.append(row);
 if(!active&&s.enabled)host.append(make('p','ai2Footnote','AI is preparing future scenes; device output remains unchanged until the next scheduled AI show.'));
 if(active)host.append(make('p','ai2Footnote','Live scheduler status and planned palette. This is not a camera feed.'));
 lastExterior=key; 
}
function renderPlans(s){
 const host=by('ai2Plans');if(!host)return;
 const days=(s.calendar||[]).slice(0,2),planNights=new Set(days.slice(0,2).map(x=>x.night)),plans=(s.plans||[]).filter(x=>planNights.has(x.night));
 const key=JSON.stringify([days,plans.map(p=>[p.night,p.theme,p.effect,p.pattern,p.speed,p.artwork,p.artSource,p.colors,p.layout,p.animationPreview?.length,p.visionLabels]),s.regenerate]);
 if(key===lastPlans&&host.childNodes.length)return;
 lastPlans=key;host.replaceChildren();
 for(const [i,d] of days.entries()){
  const p=plans.find(x=>x.night===d.night),pending=!!s.regenerate?.[d.night];
  const card=make('article','ai2PlanCard');
  card.append(make('div','ai2Date',(i===0?'TONIGHT · ':'')+dateLabel(d.night)));
  card.append(make('h4','',p?.theme||d.event||'AI is choosing the show'));
  card.append(make('p','ai2Sub',pending?'Regeneration requested · current plan remains active':p?'Ready for the existing schedule window':i<2?'Preparing automatically':'Outside the two-night AI planning window'));
  if(p){
   const frames=(p.animationPreview||[]).filter(validImage);
   if(frames.length>1){const img=make('img','ai2Preview');img.src=frames[0];img.alt='Actual planned curtain animation';animateImage(img,frames,p.animationDelays);card.append(img)}
   else if(validImage(p.preview)){const img=make('img','ai2Preview');img.src=p.preview;img.alt='Curtain artwork still';card.append(img)}
   addSwatches(card,p.layout||p.colors);
   const exterior=[p.effect,p.pattern,Number.isFinite(Number(p.speed))?'speed '+p.speed+'%':null].filter(Boolean).join(' · ');
   if(exterior)card.append(make('p','ai2Meta','Exterior · '+exterior));
   if(p.artwork)card.append(make('p','ai2Meta','Curtain · '+p.artwork));
   if(p.artSource)card.append(make('p','ai2Meta','Source · '+p.artSource));
   if(p.explanation)card.append(make('p','ai2Sub',p.explanation));
   if(p.visionLabels?.length)card.append(make('p','ai2Meta','Image labels · '+p.visionLabels.map(v=>v.label+(v.confirmed?' (confirmed)':'')).join(' · ')));
  }
  const regen=make('button','ai2Button ai2Regen',pending?'Regeneration requested':'Regenerate this night');
  regen.type='button';regen.disabled=busy||pending;regen.addEventListener('click',()=>perform('regenerate',{night:d.night}));card.append(regen);
  card.append(make('p','ai2Footnote',time(d.start)+' – '+time(d.end)+' · uses Jason Home 2 schedule'));
  host.append(card);
 }
 if(!days.length)host.append(make('p','ai2Sub','Loading the next two scheduled nights…'));
}
function renderReview(v){
 const host=by('ai2Review'),stats=by('ai2VisionStats');if(!host||!v||reviewEditing)return;
 const scanned=v.scanned??v.analyzed??0,total=v.total??0,visual=v.visionAnalyzed??v.gemmaAnalyzed??0,waiting=v.awaitingVision??Math.max(0,total-scanned);
 put(stats,'Library scan · '+scanned+' / '+total+' processed · '+visual+' visually analyzed · '+waiting+' awaiting AI · '+(v.automatic||0)+' automatic · '+(v.confirmed||0)+' confirmed · '+(v.pending||0)+' need review'+(v.busy?' · analyzing an animation':'')+(v.lastError?' · '+v.lastError:''));
 const items=v.items||[],key=JSON.stringify(items.map(a=>[a.sha,a.label,a.holiday,a.confidence,a.reanalyzing,a.preview?.length,a.source,a.originalName]));
 if(key===lastReview&&host.childNodes.length)return;
 lastReview=key;host.replaceChildren();
 if(!items.length){host.append(make('p','ai2Sub','No animation labels are waiting for review. SmolVLM2 256M processes one image at a time.'));return}
 let cardBusy=false;
 for(const a of items){
  const card=make('article','ai2ReviewCard'),top=make('div','ai2MediaRow'),copy=make('div','ai2Copy');
  copy.append(make('p','ai2Date',(a.source||'Library')+' · '+(a.originalName||'Animation')),make('h4','',a.label||'Unidentified animation'),make('p','ai2Sub','Holiday · '+(a.holiday||'Unclassified')+' · Confidence · '+(a.confidence||'unknown')),make('p','ai2Sub',[a.classification,a.colors?.join(', '),a.motion].filter(Boolean).join(' · ')));
  top.append(copy);
  const frames=(a.preview||[]).filter(validImage);
  if(frames.length){const img=make('img','ai2Preview');img.src=frames[0];img.alt='Animation being classified';animateImage(img,frames,a.delays);top.append(img)}
  card.append(top);
  if(a.description)card.append(make('p','ai2Sub',a.description));
  const fields=make('div','ai2EditFields');fields.hidden=true;
  const label=make('input','ai2Input');label.value=a.label||'';label.maxLength=120;label.setAttribute('aria-label','Correct animation label');
  const holiday=make('input','ai2Input');holiday.value=a.holiday||'';holiday.maxLength=80;holiday.setAttribute('aria-label','Correct holiday or General');fields.append(label,holiday);card.append(fields);
  const actions=make('div','ai2Actions');
  const buttons=[];
  const button=(title,fn)=>{const b=make('button','ai2Button',title);b.type='button';b.addEventListener('click',fn);buttons.push(b);actions.append(b);return b};
  const send=async(action,extra={})=>{if(cardBusy||busy)return;cardBusy=true;busy=true;mutationEpoch++;for(const b of buttons)b.disabled=true;try{const fresh=await api('vision-review',{sha:a.sha,action,...extra});reviewEditing=false;lastReview='';render(fresh)}catch(e){put(stats,e.message);for(const b of buttons)b.disabled=false}finally{cardBusy=false;busy=false;if(state)setMaster(state);void refresh()}};
  button('Confirm',()=>send('confirm'));
  const edit=button('Correct',()=>{if(fields.hidden){if(reviewEditing)return;reviewEditing=true;fields.hidden=false;edit.textContent='Save correction';label.focus();return}void send('correct',{label:label.value,holiday:holiday.value})});
  button('Cancel correction',()=>{if(!fields.hidden&&!cardBusy){reviewEditing=false;fields.hidden=true;edit.textContent='Correct';lastReview='';if(state)renderReview(state.vision||{});void refresh()}});
  button(a.reanalyzing?'Reanalysis queued':'Reanalyze',()=>send('reanalyze')).disabled=!!a.reanalyzing;
  button('Reject',()=>send('reject'));
  card.append(actions);host.append(card);
 }
}
function render(s){
 state=s;setMaster(s);
 const model=by('ai2Model'),modelName=s.model||'SmolVLM2 256M',displayModel=(modelName.includes('SmolVLM2-256M')||modelName.includes('smolvlm2-256m-video'))?'SmolVLM2 256M · Q8_0':modelName;put(model,(s.modelReady?'Online · ':'Unavailable · ')+displayModel);
 put(by('ai2Progress'),!s.authorityReady?'Waiting for original lighting scheduler':!s.authoritySynced?'Synchronizing AI control':s.lastError?'Retrying automatically · '+s.lastError:s.planning?'Preparing the next shows…':s.status||'Planning continues in the background');
 renderCurtain(s);renderExterior(s);renderPlans(s);renderReview(s.vision||{});
}
async function refresh(){
 if(loading||busy||!page()?.classList.contains('active'))return;
 const epoch=mutationEpoch;loading=true;try{const s=await api('status');if(!busy&&epoch===mutationEpoch)render(s)}catch(e){if(!busy&&epoch===mutationEpoch)put(by('ai2Progress'),e.message)}finally{loading=false;if(epoch!==mutationEpoch&&!busy)void refresh()}
}
async function perform(op,input){
 if(busy)return;busy=true;mutationEpoch++;setMaster(state);
 put(by('ai2Progress'),op==='regenerate'?'Asking AI to replace the plan for '+input.night+'…':input?.enabled?'Enabling exclusive AI control…':'Restoring original Jason Home 2 control…');
 try{render(await api(op,input))}catch(e){put(by('ai2Progress'),e.message)}
 finally{busy=false;if(state)setMaster(state);void refresh()}
}
const bytes=v=>Number.isFinite(Number(v))?(Number(v)>=1073741824?(Number(v)/1073741824).toFixed(2)+' GiB':Number(v)>=1048576?(Number(v)/1048576).toFixed(1)+' MiB':(Number(v)/1024).toFixed(1)+' KiB'):'Not reported';
const duration=v=>{if(!Number.isFinite(Number(v)))return 'Not reported';let n=Math.max(0,Math.floor(Number(v)));return Math.floor(n/86400)+'d '+Math.floor(n%86400/3600)+'h '+Math.floor(n%3600/60)+'m'};
function nextAt(hour,minute){
 const fmt=new Intl.DateTimeFormat('en-GB',{timeZone:'America/New_York',hour:'2-digit',minute:'2-digit',second:'2-digit',hourCycle:'h23'});
 const start=Math.floor(Date.now()/60000)*60000+60000;
 for(let i=0;i<1500;i++){const t=start+i*60000;if(fmt.format(t)===String(hour).padStart(2,'0')+':'+String(minute).padStart(2,'0')+':00')return t}
 return null;
}
function countdown(ms){if(!ms)return 'Not available';let x=Math.max(0,Math.floor((ms-Date.now())/1000));return Math.floor(x/3600)+'h '+Math.floor(x%3600/60)+'m'}
async function refreshHealth(){
 const host=by('ai2HealthCards'),updated=by('ai2HealthUpdated');if(!host||healthBusy)return;
 healthBusy=true;const button=by('ai2HealthRefresh');if(button)button.disabled=true;
 try{
  const r=await fetch('./api/system-health',{credentials:'same-origin',cache:'no-store'}),d=await r.json();
  if(!r.ok)throw Error(d.error||'System health is unavailable');
  healthData=d;host.replaceChildren();
  const card=(title,subtitle,rows)=>{
   const c=make('article','ai2HealthCard');c.append(make('h4','',title),make('p','ai2Sub',subtitle));
   const list=make('div','ai2HealthRows');
   for(const [k,v] of rows){const row=make('div','ai2HealthRow');row.append(make('span','ai2Sub',k),make('strong','',v??'Not reported'));list.append(row)}
   c.append(list);host.append(c);
  };
  const o=d.oracle||{},n=d.curtainNano||{},a=d.ai||{},mem=o.memoryUsedBytes,total=o.memoryTotalBytes;
  card('JH2 Oracle',o.error?'Metrics unavailable':'Host status',[
   ['Memory',mem==null?'Not reported':bytes(mem)+' / '+bytes(total)],
   ['CPU load',o.load1m==null?'Not reported':o.load1m+' / '+(o.cores??'?')+' cores'],
   ['Disk available',bytes(o.diskAvailableBytes)],['Uptime',duration(o.uptimeSeconds)]
  ]);
  card('Dedicated AI',a.modelReady?'Model reachable':'Model unavailable',[
   ['Model',a.model||safelyModel()],
   ['Loaded models',a.residentModels?.length?a.residentModels.map(x=>x.name).join(', '):a.residentModels?'None loaded':'Not reported'],
   ['Model memory',bytes(a.residentBytes)],['Interpreter',a.busy?'Working':'Ready']
  ]);
  card('Curtain Nano',n.online?'Online':'Offline / stale',[
   ['Firmware',n.firmware],['Bluetooth',n.connected===true?'Connected':n.connected===false?'Disconnected':'Not reported'],
   ['Free heap',bytes(n.heapFree)],['Uptime',duration(n.uptimeSeconds)]
  ]);
  card('Next scheduled reboots','Daily countdown · Eastern Time',[
   ['Curtain controller · 8:00 AM',countdown(nextAt(8,0))],
   ['Nano · 8:15 AM',countdown(nextAt(8,15))],
   ['Oracle · 8:30 AM',countdown(nextAt(8,30))]
  ]);
  put(updated,'Updated '+new Date(d.at||Date.now()).toLocaleTimeString()+' · read-only status');
 }catch(e){host.replaceChildren(make('p','ai2Sub','Status refresh failed · '+e.message));put(updated,'Last successful update · '+(healthData?.at?new Date(healthData.at).toLocaleTimeString():'none'))}
 finally{healthBusy=false;if(button)button.disabled=false}
}
function safelyModel(){return state?.model||'SmolVLM2 256M'}
function init(){
 const root=by('aiHomeDashboard');if(!root||!by('ai2Master'))return;
 by('ai2Master').addEventListener('click',()=>{if(typeof state?.enabled==='boolean')void perform('enable',{enabled:!state.enabled})});
 by('ai2HealthRefresh')?.addEventListener('click',()=>void refreshHealth());
 const p=page();if(p)new MutationObserver(()=>{if(p.classList.contains('active')){void refresh();void refreshHealth()}}).observe(p,{attributes:true,attributeFilter:['class']});
 void refresh();void refreshHealth();
 setInterval(()=>{if(!document.hidden){void refresh();void refreshHealth()}},30000);
}
if(document.readyState==='loading')document.addEventListener('DOMContentLoaded',init,{once:true});else init();
})();