(()=>{'use strict';
const el=(tag,cls,value)=>{const n=document.createElement(tag);if(cls)n.className=cls;if(value!==undefined)n.textContent=value;return n};
function install(){
 const page=document.querySelector('.jh2-curtain-page'),nav=page?.querySelector('.jh2-curtain-subnav');
 if(!nav||document.getElementById('jh2LibraryTab'))return false;
 const button=el('button','btn jh2-curtain-subtab','Animation Library');button.id='jh2LibraryTab';button.type='button';button.setAttribute('role','tab');
 const panel=el('section','jh2-curtain-subpanel panel');panel.id='jh2LibraryPanel';panel.hidden=true;panel.style.display='none';
 const title=el('strong','','Animation library'),intro=el('p','sub','Browse your saved SmartDawn, Funimada and Internet Art animations. Previews show the actual saved artwork.');
 const filters=el('div');filters.style.cssText='display:flex;gap:8px;flex-wrap:wrap';
 const source=el('select','field');source.setAttribute('aria-label','Animation source');
 for(const [v,t] of [['all','All libraries'],['factory','SmartDawn'],['internet','Internet Art'],['funimada','Funimada'],['imported','Imported artwork']]){const o=el('option','',t);o.value=v;source.append(o)}
 const q=el('input','field');q.placeholder='Find animation or holiday';q.type='search';q.setAttribute('aria-label','Search animation library');
 const status=el('p','sub','Choose a library.');status.setAttribute('role','status');
 const grid=el('div','jh2-curtain-effect-grid');grid.style.cssText='display:grid;grid-template-columns:repeat(auto-fit,minmax(120px,1fr));gap:8px';
 const pager=el('div','jh2-curtain-row'),prev=el('button','btn','Previous'),next=el('button','btn','Next'),count=el('span','sub');
 prev.type=next.type='button';prev.disabled=next.disabled=true;pager.append(prev,count,next);
 filters.append(source,q);panel.append(title,intro,filters,status,grid,pager);nav.append(button);page.append(panel);
 let offset=0,total=0,sequence=0,searchTimer,playBusy=false;const limit=24;
 async function request(path,options={}){
  const r=await fetch('./api/curtain/library'+path,{credentials:'same-origin',cache:'no-store',...options});
  const j=await r.json();if(!r.ok||j.ok===false)throw Error(j.error||'Library request failed');return j;
 }
 const open=()=>{for(const p of page.querySelectorAll('.jh2-curtain-subpanel')){p.hidden=p!==panel;p.style.display=p===panel?'':'none'}
 for(const b of nav.querySelectorAll('button')){b.classList.toggle('active',b===button);b.setAttribute('aria-selected',String(b===button))}load()};
 button.addEventListener('click',open);
 for(const b of nav.querySelectorAll('button:not(#jh2LibraryTab)'))b.addEventListener('click',()=>{panel.hidden=true;panel.style.display='none';button.classList.remove('active');button.setAttribute('aria-selected','false')});
 async function load(){
  const serial=++sequence;status.textContent='Loading library…';prev.disabled=next.disabled=true;
  try{
   const p=new URLSearchParams({source:source.value,q:q.value,offset:String(offset),limit:String(limit)}),data=await request('?'+p);
   if(serial!==sequence)return;total=data.total;grid.replaceChildren();count.textContent=total?String(offset+1)+'–'+Math.min(offset+data.items.length,total)+' of '+total:'0 entries';prev.disabled=offset===0;next.disabled=offset+limit>=total;
   status.textContent=total?'Select a saved animation to play it.':'No matching animations.';
   for(const a of data.items){
    const card=el('article','jh2-curtain-effect');card.style.cssText='display:flex;flex-direction:column;gap:5px;min-width:0';
    const img=el('img','jh2-effect-preview real-preview');img.loading='lazy';img.decoding='async';img.width=120;img.height=120;img.alt=a.name;
    img.src='./api/curtain/library/preview?'+new URLSearchParams({id:a.id,library:a.library});img.addEventListener('error',()=>{img.replaceWith(el('span','sub','Preview unavailable'))},{once:true});
    const name=el('strong','',a.name);name.style.overflowWrap='anywhere';const detail=el('small','',[a.library==='factory'?'SmartDawn':a.library==='funimada'?'Funimada':a.library==='imported'?'Imported':'Internet Art',a.holiday].filter(Boolean).join(' · '));
    const play=el('button','btn','Play');play.type='button';play.disabled=a.library!=='factory'&&(a.kind!=='gif'||a.frame_count<2);
    if(play.disabled)play.title='Saved still image; use Image / GIF Studio for still-image playback';
    play.addEventListener('click',async()=>{if(playBusy)return;playBusy=true;play.disabled=true;status.textContent='Preparing '+a.name+'…';try{const result=await request('/play',{method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify({id:a.id,library:a.library})});status.textContent='Queued '+a.name+' (command '+result.commandId+'). Physical playback not yet confirmed.'}catch(e){status.textContent=e.message}finally{playBusy=false;play.disabled=false}});
    card.append(img,name,detail,play);grid.append(card);
   }
  }catch(e){if(serial===sequence){grid.replaceChildren();status.textContent=e.message;prev.disabled=offset===0;next.disabled=true}}
 }
 source.addEventListener('change',()=>{offset=0;load()});q.addEventListener('input',()=>{clearTimeout(searchTimer);searchTimer=setTimeout(()=>{offset=0;load()},250)});
 prev.addEventListener('click',()=>{offset=Math.max(0,offset-limit);load()});next.addEventListener('click',()=>{if(offset+limit<total){offset+=limit;load()}});
 return true;
}
function start(){if(install())return;const observer=new MutationObserver(()=>{if(install())observer.disconnect()});observer.observe(document.body,{childList:true,subtree:true})}
if(document.readyState==='loading')document.addEventListener('DOMContentLoaded',start);else start();
})();