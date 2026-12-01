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

let reviewKey='',reviewTimers=[],reviewBusy=false;
function drawReview(v){
 const panel=by('aihReview');if(!panel||!v)return;
 const info=by('aihReviewStatus');
 text(info,v.analyzed+' / '+v.total+' analyzed · '+(v.automatic||0)+' auto-classified · '+v.confirmed+' confirmed · '+v.pending+' need review'+(v.busy?' · Analyzing animation…':'')+(v.lastError?' · '+v.lastError:''));
 const key=JSON.stringify(v.items);if(key===reviewKey)return;reviewKey=key;
 reviewTimers.forEach(clearTimeout);reviewTimers=[];
 const list=by('aihReviewItems');list.replaceChildren();
 if(!v.items?.length){list.append(element('p','sub','No labels waiting for review. New animations are analyzed automatically.'));return}
 for(const a of v.items){
  const card=element('article','aihCard'),row=element('div','aihCardTop'),details=element('div');
  details.append(element('div','aihDate',a.source+' · '+a.originalName),element('h3','',a.label),element('p','sub','Holiday: '+a.holiday+' · Confidence: '+a.confidence+(a.classification?' · '+a.classification:'')),element('p','sub',(a.colors||[]).join(', ')+' · '+(a.motion||'')));
  row.append(details);
  const frames=(a.preview||[]).filter(x=>/^data:image\/png;base64,[A-Za-z0-9+/=]+$/.test(x));
  if(frames.length){const img=element('img','aihPreview');img.src=frames[0];img.alt='Actual animation under review';row.append(img);let i=0;const advance=()=>{if(!img.isConnected)return;i=(i+1)%frames.length;img.src=frames[i];reviewTimers.push(setTimeout(advance,Math.max(100,Number(a.delays?.[i])||180)));if(reviewTimers.length>80)reviewTimers=reviewTimers.slice(-40)};reviewTimers.push(setTimeout(advance,180))}
  card.append(row,element('p','sub',a.description||''));
  const fields=element('div');fields.style.display='none';fields.style.gap='8px';fields.hidden=true;
  const label=element('input');label.type='text';label.maxLength=120;label.value=a.label;label.setAttribute('aria-label','Correct animation label');
  const holiday=element('input');holiday.type='text';holiday.maxLength=80;holiday.value=a.holiday;holiday.setAttribute('aria-label','Correct holiday');fields.append(label,holiday);
  const buttons=element('div');buttons.style.display='flex';buttons.style.flexWrap='wrap';buttons.style.gap='6px';
  const btn=(name,fn)=>{const b=element('button','btn',name);b.type='button';b.addEventListener('click',fn);buttons.append(b);return b};
  const send=async(action,extra={})=>{if(reviewBusy)return;reviewBusy=true;for(const b of buttons.children)b.disabled=true;try{draw(await api('vision-review',{sha:a.sha,action,...extra}));}catch(e){text(info,e.message);for(const b of buttons.children)b.disabled=false}finally{reviewBusy=false}};
  btn('Confirm',()=>send('confirm'));btn('Correct',()=>{if(fields.hidden){fields.hidden=false;fields.style.display='grid';label.focus();return}send('correct',{label:label.value,holiday:holiday.value})});btn(a.reanalyzing?'Reanalysis queued':'Reanalyze',()=>send('reanalyze')).disabled=!!a.reanalyzing;btn('Reject',()=>send('reject'));
  card.append(fields,buttons);list.append(card);
 }
}

let currentKey='',currentTimer=null;
function drawCurrent(s){
 const host=by('aihCurrentCurtain');if(!host)return;
 const c=s.curtain||{},p=(s.plans||[]).find(x=>x.assetSha===c.sha256&&x.night===c.night);
 const delivered=c.active&&c.online&&c.connected&&c.commandState==='applied'&&c.bleTransmitted===true;
 const frames=delivered?(p?.animationPreview||[]).filter(x=>/^data:image\/png;base64,[A-Za-z0-9+/=]+$/.test(x)):[];
 const key=JSON.stringify([c.phase,c.sha256,c.night,c.active,c.online,c.connected,c.commandState,c.bleTransmitted,c.physicalPlaybackConfirmed,p?.artwork,frames.length]);
 if(key===currentKey)return;currentKey=key;clearTimeout(currentTimer);host.replaceChildren();
 const row=element('div','aihCardTop'),copy=element('div');copy.append(element('h3','','Current Curtain'),element('p','sub',!s.enabled?'Original scheduler controls the curtain':!c.active?'No AI curtain show currently scheduled':!delivered?'Awaiting live playback acknowledgment':p?.artwork||'Current AI curtain animation'),element('p','sub',delivered?(c.physicalPlaybackConfirmed?'Controller playback confirmed':'Bluetooth delivery acknowledged · not a camera feed'):(c.phase||'Checking device')));row.append(copy);
 if(frames.length){const img=element('img','aihPreview');img.alt='Preview of the acknowledged current curtain animation';img.src=frames[0];img.style.width='140px';img.style.height='140px';img.style.imageRendering='pixelated';row.append(img);let i=0;const advance=()=>{if(!img.isConnected)return;i=(i+1)%frames.length;img.src=frames[i];currentTimer=setTimeout(advance,Math.max(100,Number(p.animationDelays?.[i])||180))};currentTimer=setTimeout(advance,Math.max(100,Number(p.animationDelays?.[0])||180))}
 host.append(row);
}
function drawRocker(s){
 const b=by('aihToggle');if(!b)return;
 const known=typeof s?.enabled==='boolean',on=known&&s.enabled;
 b.setAttribute('aria-label','AI Home control');
 b.setAttribute('aria-checked',String(on));
 b.disabled=busy||!known||(!s.authorityReady&&!on);
 b.setAttribute('aria-busy',String(busy));
 Object.assign(b.style,{display:'grid',gridTemplateColumns:'1fr 1fr',gap:'3px',width:'138px',minWidth:'138px',height:'58px',padding:'4px',borderRadius:'12px',flexShrink:'0',border:'1px solid '+(on?'#41856e':'#485463'),background:on?'#18372d':'#141a22',boxShadow:on?'0 0 12px #50cfa32e, inset 0 2px 5px #0006':'inset 0 2px 7px #0009',opacity:busy?'.75':'1',cursor:b.disabled?'default':'pointer',transition:'background .2s,box-shadow .2s'});
 const makeSide=(label,active,lit)=>{
  const n=element('span','',label);
  Object.assign(n.style,{display:'flex',alignItems:'center',justifyContent:'center',fontSize:'14px',fontWeight:'800',letterSpacing:'.5px',borderRadius:'8px',border:'1px solid '+(lit?'#6bd6a9':active?'#697482':'transparent'),color:lit?'#effff5':active?'#eef1f5':'#8e9ba8',background:lit?'linear-gradient(180deg,#347b60,#20513f)':active?'linear-gradient(180deg,#3b444f,#262d35)':'transparent',boxShadow:lit?'0 1px 5px #5bd39c44':active?'0 2px 4px #0007':'none'});
  return n;
 };
 const key=String(known)+':'+String(on);
 if(b.dataset.rockerKey!==key){b.dataset.rockerKey=key;b.replaceChildren(makeSide('OFF',known&&!on,false),makeSide('ON',on,on));}
 b.title=known?(on?'AI Home is ON — tap to turn off':'AI Home is OFF — tap to turn on'):'Checking AI Home state';
}
function draw(s){
 drawCurrent(s);
 drawReview(s.vision);
 state=s;
 text(by('aihState'),s.enabled?'AI ENABLED':'AI DISABLED');by('aihState').dataset.on=String(s.enabled);
 drawRocker(s);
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
   if(p.visionLabels?.length)card.append(element('div','aihMeta',p.visionLabels.map(v=>v.label+' · '+(v.confirmed?'Confirmed':v.confidence+' confidence')).join(' / ')));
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
 loading=true;try{const result=await api('status');if(!busy)draw(result)}catch(e){text(by('aihProgress'),e.message)}finally{loading=false}
}
async function action(op,input){
 if(busy)return;busy=true;drawRocker(state);by('aihStop').disabled=true;
 text(by('aihProgress'),op==='regenerate'?'Requesting a new show for '+input.night+'…':op==='stop'?'Stopping tonight’s show…':input?.enabled?'Enabling autonomous control…':'Restoring original control…');
 try{draw(await api(op,input))}catch(e){text(by('aihProgress'),e.message)}finally{busy=false;if(state)draw(state);void refresh()}
}
function init(){
 if(!by('aihToggle'))return;
 drawRocker(null);
 if(!by('aihCurrentCurtain')){const section=element('section','aihCard');section.id='aihCurrentCurtain';section.append(element('p','sub','Checking current curtain playback…'));by('aihProgress').after(section);}
 if(!by('aihReview')){const section=element('section','aihCard');section.id='aihReview';const status=element('p','sub','Checking local vision…');status.id='aihReviewStatus';const items=element('div','aihPlans');items.id='aihReviewItems';section.append(element('h3','','AI Animation Review'),element('p','sub','Only uncertain or conflicting classifications need review. Clear filename/catalog matches are classified automatically; visual recognition runs independently.'),status,items);by('aiHomeDashboard').append(section);}
 by('aihToggle').addEventListener('click',()=>action('enable',{enabled:!state?.enabled}));
 by('aihStop').addEventListener('click',()=>action('stop',{}));
 const p=page();new MutationObserver(()=>{if(p.classList.contains('active'))void refresh()}).observe(p,{attributes:true,attributeFilter:['class']});
 if(location.hash==='#ai-home'){document.querySelector('.tab[data-tab="ai-home"]')?.click();history.replaceState(null,'',location.pathname+location.search)}
 void refresh();setInterval(()=>{if(!document.hidden)void refresh()},15000);
}
if(document.readyState==='loading')document.addEventListener('DOMContentLoaded',init,{once:true});else init();
})();
