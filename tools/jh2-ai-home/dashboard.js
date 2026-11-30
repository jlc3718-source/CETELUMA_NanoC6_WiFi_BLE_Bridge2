(()=>{
'use strict';
const by=id=>document.getElementById(id),text=(el,s)=>{el.textContent=String(s??'')};
const element=(tag,cls,value)=>{const e=document.createElement(tag);if(cls)e.className=cls;if(value!==undefined)text(e,value);return e};
let state=null,busy=false,loading=false;
const page=()=>document.querySelector('.page[data-page="ai-home"]');
async function api(op,input){
 const r=await fetch('./api/ai-home',{method:'POST',headers:{'Content-Type':'application/json'},credentials:'same-origin',cache:'no-store',body:JSON.stringify({op,input})});
 const j=await r.json();if(!r.ok||j.error)throw Error(j.error||'AI Home service unavailable');return j;
}
const fmt=x=>new Date(x).toLocaleTimeString([],{hour:'numeric',minute:'2-digit'});
const day=x=>new Date(x+'T12:00:00').toLocaleDateString([],{weekday:'long',month:'short',day:'numeric'});
function draw(s){
 state=s;
 text(by('aihState'),s.enabled?'AI ENABLED':'AI DISABLED');by('aihState').dataset.on=String(s.enabled);
 text(by('aihToggle'),s.enabled?'ON':'OFF');by('aihToggle').setAttribute('aria-checked',String(s.enabled));by('aihToggle').disabled=busy||!s.authorityReady&&!s.enabled;
 text(by('aihControlText'),s.enabled?'AI controls lights and curtain automatically.':'Original Jason Home 2 settings are in control.');
 text(by('aihProgress'),!s.authorityReady?'Waiting for the lighting scheduler':!s.authoritySynced?'Synchronizing AI authority':s.enabled?(s.lastError?'Automatically retrying: '+s.lastError:s.planning?'AI is preparing the nightly show…':s.status||'Ready'):'Enable AI Home to let the local model manage every show.');
 text(by('aihModel'),s.modelReady?'Local AI online':'Local AI unavailable');
 by('aihStop').disabled=busy||!s.enabled||s.holdUntil>Date.now();
 text(by('aihStop'),s.holdUntil>Date.now()?'Tonight stopped':'Stop tonight');
 const box=by('aihPlans');box.replaceChildren();
 const plans=(s.plans||[]).filter(p=>p.end>Date.now());
 for(const [i,p] of plans.entries()){
  const card=element('article','aihCard'),top=element('div','aihCardTop'),copy=element('div');
  copy.append(element('div','aihDate',(i===0?'TONIGHT  ·  ':'NEXT  ·  ')+day(p.night)),element('h3','',p.theme),element('p','sub',p.event));top.append(copy);
  if(/^data:image\/png;base64,[A-Za-z0-9+/=]+$/.test(p.preview||'')){const im=element('img','aihPreview');im.src=p.preview;im.alt='Curtain artwork preview';top.append(im)}
  card.append(top);
  const colors=element('div','aihColors');for(const c of p.colors||[]){if(!/^#[0-9a-f]{6}$/i.test(c))continue;const sw=element('i');sw.style.background=c;sw.title=c;colors.append(sw)}
  card.append(colors,element('div','aihMeta','Lighting · '+p.effect+' / '+p.pattern+' / speed '+p.speed),element('div','aihMeta','Curtain · '+p.artwork),element('div','aihMeta',p.artSource),element('div','aihMeta',fmt(p.start)+' – '+fmt(p.end)+' · existing schedule'),element('p','sub',p.explanation));box.append(card);
 }
 if(!plans.length)box.append(element('p','sub',s.enabled?'The AI is preparing a show automatically. No input needed.':'No AI plan while disabled.'));
 const c=s.curtain||{},core=s.core||{};
 const a=core.active?'Lighting: scheduled AI scene active':s.enabled?'Lighting: waiting for show window':'Lighting: original scheduler';
 const b=c.physicalPlaybackConfirmed?'Curtain: playback confirmed':c.bleTransmitted?'Curtain: Bluetooth delivery acknowledged':c.commandState?'Curtain: '+c.commandState:c.connected?'Curtain: connected':'Curtain: awaiting device connection';
 text(by('aihDevice'),a+' · '+b);
}
async function refresh(){
 if(loading||busy||!page()?.classList.contains('active'))return;
 loading=true;try{draw(await api('status'))}catch(e){text(by('aihProgress'),e.message)}finally{loading=false}
}
async function action(op,input){
 if(busy)return;busy=true;by('aihToggle').disabled=true;by('aihStop').disabled=true;
 text(by('aihProgress'),op==='stop'?'Stopping tonight’s show…':input?.enabled?'Enabling autonomous control…':'Restoring original control…');
 try{draw(await api(op,input))}catch(e){text(by('aihProgress'),e.message)}finally{busy=false;if(state)draw(state);void refresh()}
}
function init(){
 if(!by('aihToggle'))return;
 by('aihToggle').addEventListener('click',()=>action('enable',{enabled:!state?.enabled}));
 by('aihStop').addEventListener('click',()=>action('stop',{}));
 const p=page();new MutationObserver(()=>{if(p.classList.contains('active'))void refresh()}).observe(p,{attributes:true,attributeFilter:['class']});
 if(location.hash==='#ai-home'){document.querySelector('.tab[data-tab="ai-home"]')?.click();history.replaceState(null,'',location.pathname+location.search)}
 void refresh();setInterval(()=>{if(!document.hidden)void refresh()},15000);
}
if(document.readyState==='loading')document.addEventListener('DOMContentLoaded',init,{once:true});else init();
})();
