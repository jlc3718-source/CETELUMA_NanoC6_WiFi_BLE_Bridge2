(()=>{
'use strict';
const by=id=>document.getElementById(id),text=(el,s)=>{el.textContent=String(s??'')};
const element=(tag,cls,value)=>{const e=document.createElement(tag);if(cls)e.className=cls;if(value!==undefined)text(e,value);return e};
let state=null,busy=false,loading=false,previewTimers=[],lastPlansKey='';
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
 text(by('aihControlText'),s.enabled?'AI controls lights and curtain automatically.':'Original settings control playback. AI continues preparing shows.');
 text(by('aihProgress'),!s.authorityReady?'Waiting for the lighting scheduler':!s.authoritySynced?'Synchronizing AI authority':(s.lastError?'Automatically retrying: '+s.lastError:s.planning?'AI is preparing upcoming shows…':s.status||'Preparing shows'));
 text(by('aihModel'),s.modelReady?'Local AI online':'Local AI unavailable');
 by('aihStop').disabled=busy||!s.enabled||s.holdUntil>Date.now();
 text(by('aihStop'),s.holdUntil>Date.now()?'Tonight stopped':'Stop tonight');
 const box=by('aihPlans');
 const days=(s.calendar||[]).slice(0,7);
 const key=JSON.stringify([days,s.plans,s.regenerate,busy]);
 if(key!==lastPlansKey){lastPlansKey=key;previewTimers.forEach(clearTimeout);previewTimers=[];box.replaceChildren();
 for(const [i,date] of days.entries()){
  const p=(s.plans||[]).find(x=>x.night===date.night),pending=!!s.regenerate?.[date.night];
  const card=element('article','aihCard'),top=element('div','aihCardTop'),copy=element('div');card.dataset.pending=String(pending);
  copy.append(element('div','aihDate',(i===0?'TONIGHT  ·  ':'')+day(date.night)),element('h3','',p?.theme||date.event||'Upcoming show'),element('p','sub',pending?'Regenerating — previous show retained':p?'Ready to play':'Preparing automatically'));top.append(copy);
  const valid=x=>/^data:image\/png;base64,[A-Za-z0-9+/=]+$/.test(x||'');
  const frames=(p?.animationPreview||[]).filter(valid);
  if(frames.length>1){const im=element('img','aihPreview');im.src=frames[0];im.alt='Actual planned curtain animation';top.append(im);let n=0;const advance=()=>{if(!im.isConnected)return;n=(n+1)%frames.length;im.src=frames[n];const timer=setTimeout(advance,Math.max(100,Number(p.animationDelays?.[n])||180));previewTimers.push(timer);if(previewTimers.length>100)previewTimers=previewTimers.filter((_,i)=>i>50)};previewTimers.push(setTimeout(advance,Math.max(100,Number(p.animationDelays?.[0])||180)))}
  else if(valid(p?.preview)){const im=element('img','aihPreview');im.src=p.preview;im.alt='Curtain artwork still — animated preview being prepared';top.append(im)}
  card.append(top);
  if(p){const colors=element('div','aihColors');colors.setAttribute('aria-label','Actual lighting color layout');for(const c of p.layout||p.colors||[]){if(!/^#[0-9a-f]{6}$/i.test(c))continue;const sw=element('i');sw.style.background=c;sw.title=c;colors.append(sw)}
   card.append(colors,element('div','aihMeta','Lighting · '+p.effect+' / '+p.pattern+' / speed '+p.speed),element('div','aihMeta','Curtain · '+p.artwork),element('div','aihMeta',p.artSource),element('p','sub',p.explanation));
   const regen=element('button','btn aihRegen',pending?'✓ Regeneration requested':'↻ Regenerate this night');regen.type='button';regen.disabled=busy||pending;regen.addEventListener('click',()=>action('regenerate',{night:p.night}));card.append(regen);
  }
  card.append(element('div','aihMeta',fmt(date.start)+' – '+fmt(date.end)+' · existing schedule'));box.append(card);
 }
 if(!days.length)box.append(element('p','sub','Loading seven-day schedule…'));
 }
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
 text(by('aihProgress'),op==='regenerate'?'Requesting a new show for '+input.night+'…':op==='stop'?'Stopping tonight’s show…':input?.enabled?'Enabling autonomous control…':'Restoring original control…');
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
