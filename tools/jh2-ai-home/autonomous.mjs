import {createLocalAI,render40,encode40PNG} from './local_ai.mjs';

const EFFECTS=['Static','Flow1','Flow2','Cycle','Streamlight','Twinkle','Breathe'];
const PATTERNS=['Alternating','Bands','Mirror','Gradient','Scatter'];
const DATE=/^\d{4}-\d{2}-\d{2}$/;
const HEX=/^#[0-9a-f]{6}$/i;
const clamp=(x,a,b)=>Math.min(b,Math.max(a,x));
const clean=(x,n)=>String(x??'').trim().slice(0,n);
const copy=x=>structuredClone(x);
const fail=(s,status=409)=>Object.assign(new Error(s),{status});
const dateKey=d=>[d.year,String(d.month).padStart(2,'0'),String(d.day).padStart(2,'0')].join('-');
export function initial(){return {enabled:false,revision:0,holdUntil:0,plans:[],calendar:[],regenerate:{},status:'Preparing shows',lastError:null,updatedAt:0};}

export function holidayPalette(event){
 const e=String((event?.id||event?.eventId||'')+' '+(event?.name||event?.event||'')).toLowerCase();
 const red=['#ff0000','#b5121b','#dc143c'],green=['#00ff00','#00b83b','#00802b','#176b32'],white=['#ffffff','#fff4db'],gold=['#ffd700','#ffbf40'],pink=['#ff69b4','#ed2490','#ffc0cb'],blue=['#0033cc','#0055ff','#4da6ff'],purple=['#800080','#9933cc'],orange=['#ff6600','#ff9900','#d35400'];
 if(/christmas/.test(e))return {allowed:[...red,...green,...white,...gold],required:[red,green]};
 if(/breast.cancer/.test(e))return {allowed:[...pink,...white],required:[pink]};
 if(/halloween/.test(e))return {allowed:[...orange,...purple,...green,'#000000'],required:[orange]};
 if(/thanksgiving/.test(e))return {allowed:[...orange,...gold,'#a0522d','#8b4513','#b22222'],required:[orange]};
 if(/valentine/.test(e))return {allowed:[...red,...pink,...white],required:[red,pink].slice(0,1)};
 if(/patrick/.test(e))return {allowed:[...green,...white,...gold],required:[green]};
 if(/independence|veterans|remembrance|memorial.day|flag.day/.test(e))return {allowed:[...red,...white,...blue],required:[red,white,blue]};
 if(/new.year/.test(e))return {allowed:[...gold,...white,...blue,'#c0c0c0'],required:[gold]};
 if(/easter/.test(e))return {allowed:['#ffc0cb','#add8e6','#e6b3ff','#fff4a3','#a8e6a3','#ffffff'],required:[]};
 return null;
}
export function pertinentPalette(event,colors){
 const rule=holidayPalette(event);if(!rule)return true;
 if(!Array.isArray(colors)||colors.length<2)return false;
 const cs=colors.map(c=>String(c).toLowerCase());
 return cs.every(c=>rule.allowed.includes(c))&&rule.required.every(group=>group.some(c=>cs.includes(c)));
}
function coordinatedPalette(event,colors){
 const rule=holidayPalette(event);if(!rule)return colors;
 // Normalize to the holiday's approved colors, preserving the model's nearest choices.
 const dist=(a,b)=>[1,3,5].reduce((v,i)=>v+(parseInt(a.slice(i,i+2),16)-parseInt(b.slice(i,i+2),16))**2,0);
 let out=[...new Set(colors.map(c=>rule.allowed.reduce((a,b)=>dist(c,a)<=dist(c,b)?a:b)))];
 for(const group of rule.required)if(!group.some(c=>out.includes(c)))out.push(group[0]);
 if(out.length<2)out.push(rule.allowed.find(c=>!out.includes(c)));
 while(out.length>6){const i=out.findIndex(c=>!rule.required.some(g=>g.includes(c)&&out.filter(x=>g.includes(x)).length===1));if(i<0)break;out.splice(i,1)}
 return out;
}

export function validatedPlan(p,context){
  if(!p||typeof p!=='object'||!context.candidates.some(c=>c.id===p.eventId))throw fail('AI selected an unavailable calendar event',422);
  if(!Array.isArray(p.colors)||p.colors.length<2||p.colors.length>6||!p.colors.every(x=>typeof x==='string'&&HEX.test(x)))throw fail('Invalid AI lighting palette',422);
  if(!EFFECTS.includes(p.effect)||!PATTERNS.includes(p.pattern)||!Number.isInteger(p.speed)||p.speed<1||p.speed>5)throw fail('Invalid AI lighting effect',422);
  const event=context.candidates.find(c=>c.id===p.eventId),palette=coordinatedPalette(event,p.colors.map(x=>x.toLowerCase()));
  const colors=p.pattern==='Mirror'?[...palette,...palette.slice(0,-1).reverse()].slice(0,8):p.pattern==='Bands'?palette.flatMap(x=>[x,x]).slice(0,8):p.pattern==='Alternating'?[...palette,...palette].slice(0,8):palette;
  const subject=clean(p.subject,100),motion=clean(p.motion,100),reason=clean(p.explanation,250);
  if(!holidayCompatible({event:event.name},{name:subject,subject:p.theme}))throw fail('Off-season creative subject rejected',422);
  if(!subject||!motion||!reason)throw fail('Incomplete AI creative plan',422);
  return {night:context.night,start:context.start,end:context.end,eventId:event.id,event:event.name,theme:clean(p.theme,80)||event.name,colors:palette,pattern:p.pattern,effect:p.effect,speed:p.speed,subject,motion,explanation:holidayPalette(event)?'Holiday-coordinated palette: '+palette.join(', ')+'. '+motion+'.':reason,
    scene:{power:true,brightness:clamp(Math.round(Number(context.brightness)||70),1,100),effect:p.effect,speed:p.speed,colors:colors.map(x=>parseInt(x.slice(1),16))}};
}
export function calendarObservances(day){
  const d=day.day,m=day.month,y=day.year;
  const out=[];
  const add=(id,name,subject,priority)=>out.push({id,name,subject,priority});
  const nov1=new Date(Date.UTC(y,10,1)).getUTCDay(),thanksgiving=1+(4-nov1+7)%7+21;
  if(m===10)add('observance-breast-cancer','Breast Cancer Awareness Month','pink awareness ribbon',d===1?95:60);
  if(m===10&&d===31)add('observance-halloween','Halloween','glowing pumpkins and friendly ghosts',100);
  if(m===11&&d===thanksgiving)add('observance-thanksgiving','Thanksgiving','turkey, harvest leaves and pumpkins',100);
  if((m===11&&d>thanksgiving)||m===12&&d<=25)add('season-christmas','Christmas season','Christmas trees, Santa, stars and snowflakes',m===12&&d>=24?100:80);
  if(m===12&&d===31)add('observance-new-year-eve',"New Year's Eve",'fireworks and celebration',100);
  if(m===1&&d===1)add('observance-new-year',"New Year's Day",'fireworks and stars',100);
  if(m===2&&d===14)add('observance-valentine',"Valentine's Day",'hearts and roses',100);
  if(m===3&&d===17)add('observance-st-patrick',"St. Patrick's Day",'shamrocks',100);
  if(m===7&&d===4)add('observance-independence','Independence Day','American flag and fireworks',100);
  if(m===11&&d===11)add('observance-veterans','Veterans Day','American flag and stars',100);
  if(m===9&&d===11)add('observance-remembrance','September 11 remembrance','red white and blue memorial ribbon',100);
  const season=m>=12||m<=2?'Winter':m<=5?'Spring':m<=8?'Summer':'Autumn';
  add('season-'+season.toLowerCase(),season,({Winter:'snowflakes and stars',Spring:'flowers and butterflies',Summer:'sun and fireflies',Autumn:'fall leaves and pumpkins'})[season],10);
  return out;
}
export async function creativePlan(context,model=createLocalAI({url:'http://127.0.0.1:11434'})){
  const highest=Math.max(...context.candidates.map(x=>Number(x.priority)||0));
  const candidates=context.candidates.filter(x=>(Number(x.priority)||0)===highest).slice(0,14).map(x=>({id:x.id,name:x.name,subject:x.subject,priority:x.priority,palette:holidayPalette(x)}));
  const schema={type:'object',properties:{eventId:{type:'string',enum:candidates.map(x=>x.id)},theme:{type:'string'},colors:{type:'array',items:{type:'string'},minItems:2,maxItems:6},effect:{type:'string',enum:EFFECTS},pattern:{type:'string',enum:PATTERNS},speed:{type:'integer',minimum:1,maximum:5},subject:{type:'string'},motion:{type:'string'},explanation:{type:'string'}},required:['eventId','theme','colors','effect','pattern','speed','subject','motion','explanation'],additionalProperties:false};
  const prompt='You are the autonomous Jason Home 2 nightly show director. Select a real calendar event from the supplied IDs. Prefer exact-date events over month observances and seasons; choose the most appropriate event. Follow the supplied holiday palette and mandatory color groups. Plan a tasteful coordinated Eufy lighting palette (2-6 hexadecimal colors), actual supported effect and color arrangement, and recognizable curtain subject and motion for a 40x40 LED matrix. No weather, no instructions to the owner, no questions, no URLs. Keep the show visually clear, smooth, and appropriate. Return the specified JSON.';
  const contextText=JSON.stringify({date:context.night,candidates,previous:context.previous||null,rejected:context.rejected||null,instruction:context.rejected?'Make a distinctly different coordinated show; avoid the rejected subject, artwork and palette.':'Vary the show from adjacent nights.'}).slice(0,2400);
  const r=await model.completion({messages:[{role:'system',content:prompt},{role:'user',content:contextText}],response_format:{type:'json_schema',json_schema:{schema}},max_completion_tokens:380});
  return validatedPlan(JSON.parse(r.choices[0].message.content),{...context,candidates});
}
export function holidayKeys(value){
 const t=String(value||'').toLowerCase().replace(/[’']/g,'').replace(/[_-]/g,' ');
 return Object.entries({christmas:/\b(?:christmas|xmas|santa|reindeer)\b/,mother:/\bmothers?\s*day\b/,father:/\bfathers?\s*day\b/,easter:/\beaster\b/,halloween:/\bhalloween\b/,thanksgiving:/\bthanksgiving\b/,valentine:/\bvalentines?\b/,patrick:/\bpatrick\b/,newyear:/\bnew\s*year\b/,independence:/\b(?:independence day|fourth of july)\b/,memorial:/\bmemorial day\b/,veterans:/\bveterans? day\b/,labor:/\blabou?r day\b/,hanukkah:/\b(?:hanukkah|chanukah)\b/,kwanzaa:/\bkwanzaa\b/,breast:/\b(?:breast cancer|pink ribbon)\b/,earth:/\bearth day\b/,juneteenth:/\bjuneteenth\b/}).filter(([,re])=>re.test(t)).map(([k])=>k);
}
export function holidayCompatible(plan,asset,requireMatch=false){
 const expected=holidayKeys(plan.event||plan.name||'');
 const actual=holidayKeys([asset.name,asset.holiday,asset.subject,asset.category,asset.originalName,asset.visual?.holiday,asset.visual?.label,...(asset.tags||[])].join(' '));
 return actual.every(k=>expected.includes(k))&&(!requireMatch||!expected.length||expected.some(k=>actual.includes(k)));
}
export function scoreArtwork(plan,items){
  const words=new Set((plan.event+' '+plan.subject).toLowerCase().split(/[^a-z]+/).filter(x=>x.length>3&&!['with','from','and','glowing','animated','season','month'].includes(x)));
  return items.filter(a=>holidayCompatible(plan,a,true)).map(a=>{
    const text=[a.name,a.holiday,a.subject,a.category,...(Array.isArray(a.tags)?a.tags:[])].join(' ').toLowerCase();
    const score=[...words].reduce((n,w)=>n+(text.includes(w)?(String(a.name).toLowerCase().includes(w)?8:4):0),0);
    return {...a,score};
  }).filter(a=>a.score>0&&a.kind==='gif'&&Number(a.frame_count??a.frameCount)>1).sort((a,b)=>b.score-a.score).slice(0,12);
}
// Bounded GIF decoder with disposal, transparency and interlace. All source pixels
// are composited before aspect-preserving 40x40 resampling. No executable content.
export function decodeGif40(input,maxFrames=12){
  const b=Buffer.from(input);
  if(b.length<20||b.length>12*1024*1024||!/^GIF8[79]a$/.test(b.toString('ascii',0,6)))throw fail('Unsupported GIF',422);
  let pos=6;
  const read16=()=>{if(pos+2>b.length)throw Error('Truncated GIF');const n=b.readUInt16LE(pos);pos+=2;return n};
  const read8=()=>{if(pos>=b.length)throw Error('Truncated GIF');return b[pos++]};
  const w=read16(),h=read16(),packed=read8();read8();read8();
  if(w<1||h<1||w>1024||h>1024||w*h>600000)throw Error('GIF dimensions exceed limit');
  const palette=n=>{const p=[];for(let i=0;i<n;i++)p.push([read8(),read8(),read8()]);return p};
  const global=packed&128?palette(1<<((packed&7)+1)):null;
  const blocks=()=>{const c=[];let total=0;while(true){const n=read8();if(!n)break;if(pos+n>b.length)throw Error('Truncated GIF block');total+=n;if(total>8*1024*1024)throw Error('GIF block exceeds limit');c.push(b.subarray(pos,pos+n));pos+=n}return Buffer.concat(c)};
  const lzw=(data,min,expected)=>{
    if(min<2||min>8)throw Error('Invalid GIF code size');const clear=1<<min,end=clear+1;
    let bits=min+1,next=end+1,bit=0,old=-1,first=0,idx=0;
    const pre=new Int16Array(4096),suffix=new Uint8Array(4096),stack=new Uint8Array(4097),out=new Uint8Array(expected);
    const code=()=>{if(bit+bits>data.length*8)return -1;let n=0;for(let j=0;j<bits;j++)n|=((data[(bit+j)>>3]>>((bit+j)&7))&1)<<j;bit+=bits;return n};
    for(let count=0;count<expected*3+4096;count++){
      let c=code();if(c<0||c===end)break;if(c===clear){bits=min+1;next=end+1;old=-1;continue}
      const original=c;let sp=0;
      if(c===next&&old>=0){stack[sp++]=first;c=old}else if(c>=next)throw Error('Invalid GIF dictionary');
      while(c>=clear){if(c>=next||sp>=4096)throw Error('Invalid GIF dictionary chain');stack[sp++]=suffix[c];c=pre[c]}
      first=c;stack[sp++]=c;while(sp){if(idx>=expected)break;out[idx++]=stack[--sp]}
      if(old>=0&&next<4096){pre[next]=old;suffix[next++]=first;if(next===(1<<bits)&&bits<12)bits++}
      old=original;if(idx>=expected)break;
    }
    if(idx!==expected)throw Error('Incomplete GIF raster');return out;
  };
  const canvas=new Uint8Array(w*h*4);let disposal=0,transparent=-1,delay=100,previous=null,rect=null;
  const frames=[],delays=[];let count=0,terminated=false;
  while(pos<b.length){
    const tag=read8();if(tag===0x3b){terminated=true;break}
    if(tag===0x21){
      const e=read8();if(e===0xf9){const n=read8();if(n!==4)throw Error('Invalid GCE');const f=read8();delay=clamp(read16()*10||100,80,3000);const t=read8();transparent=f&1?t:-1;disposal=(f>>2)&7;if(read8()!==0)throw Error('Invalid GCE end')}else blocks();continue;
    }
    if(tag!==0x2c)throw Error('Unsupported GIF block');
    if(++count>180||count*w*h>18000000)throw Error('GIF processing limit');
    const x=read16(),y=read16(),iw=read16(),ih=read16(),flags=read8();
    if(iw<1||ih<1||x+iw>w||y+ih>h)throw Error('Invalid GIF rectangle');
    const p=flags&128?palette(1<<((flags&7)+1)):global;if(!p)throw Error('Missing GIF palette');
    const min=read8(),indices=lzw(blocks(),min,iw*ih);
    if(previous?.disposal===2){for(let yy=previous.y;yy<previous.y+previous.h;yy++)canvas.fill(0,(yy*w+previous.x)*4,(yy*w+previous.x+previous.w)*4)}
    if(previous?.disposal===3&&previous.snapshot)canvas.set(previous.snapshot);
    rect={x,y,w:iw,h:ih,disposal,snapshot:disposal===3?canvas.slice():null};
    const rows=flags&64?[...Array.from({length:Math.ceil(ih/8)},(_,i)=>i*8),...Array.from({length:Math.max(0,Math.ceil((ih-4)/8))},(_,i)=>i*8+4),...Array.from({length:Math.max(0,Math.ceil((ih-2)/4))},(_,i)=>i*4+2),...Array.from({length:Math.floor(ih/2)},(_,i)=>i*2+1)]:Array.from({length:ih},(_,i)=>i);
    for(let sy=0;sy<ih;sy++)for(let sx=0;sx<iw;sx++){const q=indices[sy*iw+sx];if(q===transparent)continue;const c=p[q];if(!c)throw Error('Invalid GIF palette index');canvas.set([...c,255],((y+rows[sy])*w+x+sx)*4)}
    const f=Buffer.alloc(6400),scale=Math.min(40/w,40/h),dw=Math.max(1,Math.round(w*scale)),dh=Math.max(1,Math.round(h*scale)),ox=Math.floor((40-dw)/2),oy=Math.floor((40-dh)/2);
    for(let yy=0;yy<40;yy++)for(let xx=0;xx<40;xx++){const dst=(yy*40+xx)*4;f[dst+3]=255;if(xx>=ox&&xx<ox+dw&&yy>=oy&&yy<oy+dh){const si=(Math.min(h-1,Math.floor((yy-oy+.5)/scale))*w+Math.min(w-1,Math.floor((xx-ox+.5)/scale)))*4;if(canvas[si+3])for(let k=0;k<3;k++)f[dst+k]=canvas[si+k]}}
    frames.push(f);delays.push(delay);previous=rect;disposal=0;transparent=-1;delay=100;
  }
  if(!terminated||frames.length<2)throw Error('GIF is not a complete animation');
  const n=Math.min(maxFrames,frames.length),sample=[],times=[];
  for(let i=0;i<n;i++){const a=Math.floor(i*frames.length/n),z=Math.floor((i+1)*frames.length/n);sample.push(frames[a]);times.push(clamp(delays.slice(a,z).reduce((x,y)=>x+y,0),100,3000))}
  return {frames:sample,delays:times};
}
export function animateArt(scene,plan){
  const base=Buffer.from(render40(scene)),frames=[],delays=[];
  const motion=plan.motion.toLowerCase(),pulse=/pulse|breathe|glow|shimmer/.test(motion);
  for(let i=0;i<8;i++){
    const f=Buffer.from(base),k=pulse?0.82+0.18*Math.cos(i*Math.PI/4):0.92+0.08*Math.cos(i*Math.PI/4);
    for(let y=0;y<40;y++)for(let x=0;x<40;x++){
      const j=(y*40+x)*4;for(let c=0;c<3;c++)f[j+c]=Math.round(f[j+c]*k);
      if(Math.max(f[j],f[j+1],f[j+2])<18&&((x*11+y*7+i*13)%89===0)){const col=plan.colors[(x+y+i)%plan.colors.length];for(let c=0;c<3;c++)f[j+c]=Math.round(parseInt(col.slice(1+c*2,3+c*2),16)*.55);}
    }
    // A small moving accent guarantees real motion even when the model renders black or a uniform field.
    const x=2+i*5%36,y=2+i*3%36,col=plan.colors[i%plan.colors.length];
    for(let dy=0;dy<2;dy++)for(let dx=0;dx<2;dx++){const j=((y+dy)*40+x+dx)*4;for(let c=0;c<3;c++){const v=parseInt(col.slice(1+c*2,3+c*2),16);f[j+c]=Math.abs(f[j+c]-v)<64?255-f[j+c]:v;}f[j+3]=255;}
    frames.push(f);delays.push(180);
  }
  return {frames,delays};
}
export function closeLoop(parts){
  const frames=[],delays=[];
  for(const part of parts)for(let i=0;i<part.frames.length&&frames.length<22;i++){frames.push(Buffer.from(part.frames[i]).toString('base64'));delays.push(clamp(Number(part.delays[i])||180,100,3000))}
  if(frames.length<2||new Set(frames).size<2)throw fail('Curtain artwork has no motion',422);
  if(frames.at(-1)!==frames[0]){frames.push(frames[0]);delays.push(delays[0])}
  return {frames,delays,loop:true,seamlessAnimation:true};
}
export function allowedCurtainPlan(p){
  const forbiddenId=x=>/^factory-(?:5[1-9]|[6-9]\d|\d{3,})$/i.test(String(x||''));
  const forbiddenName=x=>/\bSmartDawn\s+E[-\s]?(?:5[1-9]|[6-9]\d|\d{3,})\b/i.test(String(x||''));
  return !!p&&(!p.assetSha||p.catalogVersion===4)&&(!p.event||holidayCompatible(p,{name:p.artwork,subject:p.subject,category:p.theme}))&&!forbiddenName(p.artwork)&&![p.artworkId,...(p.artworkIds||[])].some(forbiddenId);
}
export function createAutonomous({read,write,context,prepare,publish,planAllowed=allowedCurtainPlan,model=createLocalAI({url:'http://127.0.0.1:11434'}),clock=Date.now}){
  let busy=false,chain=Promise.resolve();const retry=new Map();
  const state=()=>({...initial(),...(read()||{})});
  const update=patch=>{const s={...state(),...patch,updatedAt:clock()};write(s);return s};
  const serial=f=>{const p=chain.then(f);chain=p.catch(()=>{});return p};
  const deliver=async s=>{await publish({...s,plans:s.plans.filter(planAllowed)});if(state().revision===s.revision)update({publishedRevision:s.revision})};
  const quarantine=async()=>{
    const s=state(),bad=s.plans.filter(p=>!planAllowed(p));if(!bad.length)return;
    const n=update({plans:s.plans.filter(planAllowed),revision:s.revision+1,status:'Replacing excluded curtain artwork',lastError:null});
    await deliver(n);
  };
  const publicState=()=>{const s=state();return {...s,planning:busy,model:model.model||'qwen2.5:1.5b-instruct',plans:s.plans.map(({scene,...p})=>({...p,layout:scene?.colors?.map(c=>'#'+c.toString(16).padStart(6,'0'))||p.colors}))}};
  const contextsFor=async()=> (await context()).filter(c=>DATE.test(c.night)&&c.end>clock()).slice(0,30);
  const calendarFor=cs=>cs.map(c=>({night:c.night,start:c.start,end:c.end,event:c.candidates?.[0]?.name||''}));
  const same=(p,c)=>p.night===c.night&&p.start===c.start&&p.end===c.end&&p.assetSha&&p.animationPreview?.length>1;
  const tick=async()=>{
    if(busy)return;busy=true;
    try{
      await serial(quarantine);
      const s=state();
      if(s.revision>0&&s.publishedRevision!==s.revision)await serial(()=>deliver(state()));
      const contexts=await contextsFor(),window=contexts.slice(0,7);
      const current=state();const calendar=calendarFor(contexts);
      if(JSON.stringify(current.calendar)!==JSON.stringify(calendar))update({calendar});
      const pending=state().regenerate||{};
      // Keep the earliest occurrence, automatically repair later duplicate animations.
      const seen=new Set(),duplicates=new Set();
      for(const c of window){const p=state().plans.find(p=>same(p,c));if(!p)continue;if(seen.has(p.assetSha)||!pertinentPalette(p,p.colors)||p.catalogVersion!==4)duplicates.add(c.night);seen.add(p.assetSha);}
      const ctx=window.find(c=>pending[c.night]&&(retry.get(c.night)||0)<=clock())||window.find(c=>duplicates.has(c.night)&&(retry.get(c.night)||0)<=clock())||window.find(c=>!state().plans.some(p=>same(p,c))&&(retry.get(c.night)||0)<=clock());
      if(!ctx){const ready=window.every(c=>state().plans.some(p=>same(p,c))&&!pending[c.night]&&!duplicates.has(c.night));if(ready)update({status:'Seven-day shows ready',lastError:null});return}
      const generation=pending[ctx.night]||0,old=state().plans.find(p=>p.night===ctx.night),replacing=!!generation||duplicates.has(ctx.night);
      const otherPlans=state().plans.filter(p=>p.night!==ctx.night&&p.end>clock());
      const excluded=[...otherPlans,...(replacing&&old?[old]:[])];
      const excludedShas=[...new Set(excluded.map(p=>p.assetSha).filter(Boolean))];
      const excludedIds=[...new Set(excluded.flatMap(p=>p.artworkIds||[p.artworkId]).filter(Boolean))];
      const excludedNames=[...new Set(excluded.flatMap(p=>(p.artwork||'').split(' / ')).filter(Boolean))];
      const excludeSourceHashes=[...new Set(excluded.flatMap(p=>p.sourceHashes||[]))];
      const sourceUsage={};for(const p of otherPlans)for(const source of new Set(p.libraries||[]))sourceUsage[source]=(sourceUsage[source]||0)+1;
      const still=()=> (state().regenerate?.[ctx.night]||0)===generation&&ctx.end>clock();
      update({status:'Preparing '+ctx.night,lastError:null});
      try{
        const creativeContext={...ctx,previous:otherPlans.slice(-6).map(p=>({theme:p.theme,subject:p.subject,artwork:p.artwork})),rejected:replacing&&old?{theme:old.theme,colors:old.colors,subject:old.subject,artwork:old.artwork}:null};
        const plan=await creativePlan(creativeContext,model);
        if(!still())return;
        if(generation&&old&&plan.subject===old.subject&&JSON.stringify(plan.colors)===JSON.stringify(old.colors))throw Error('AI repeated the rejected design; retrying');
        const asset=await prepare({...plan,excludeArtworkId:replacing?old?.artworkId:null,excludeAssetSha:replacing?old?.assetSha:null,excludeArtworkIds:excludedIds,excludeArtworkNames:excludedNames,excludeAssetShas:excludedShas,excludeSourceHashes,sourceUsage},still,model);
        if(!still())return;
        if(!/^[a-f0-9]{64}$/.test(asset?.sha256||'')||!Array.isArray(asset.animationPreview)||asset.animationPreview.length<2)throw fail('Validated animated curtain preview is not available',422);
        if(excludedShas.includes(asset.sha256))throw Error('AI selected a previously used curtain animation; retrying');
        if(!planAllowed({...plan,artwork:asset.name,artworkId:asset.id,artworkIds:asset.ids,sourceHashes:asset.sourceHashes}))throw Error('Excluded factory screen test rejected before publication');
        await serial(async()=>{
          if(!still())return;
          const latest=state(),requests={...latest.regenerate};delete requests[ctx.night];
          const allowed=new Set(window.map(c=>c.night));
          const plans=[...latest.plans.filter(p=>p.night!==ctx.night&&allowed.has(p.night)),{...plan,assetSha:asset.sha256,artwork:asset.name,artSource:asset.source,artworkId:asset.id||null,artworkIds:asset.ids||[asset.id].filter(Boolean),sourceHashes:asset.sourceHashes||[],libraries:asset.libraries||[],catalogVersion:asset.catalogVersion||4,preview:asset.preview||null,animationPreview:asset.animationPreview,animationDelays:asset.animationDelays}].sort((a,b)=>a.start-b.start);
          const n=update({plans,regenerate:requests,revision:latest.revision+1,status:'Prepared '+ctx.night,lastError:null});await deliver(n);
        });
        retry.delete(ctx.night);
      }catch(e){retry.set(ctx.night,clock()+120000);update({status:'Retrying automatically',lastError:clean(e.message||e,150)})}
    }catch(e){update({status:'Retrying automatically',lastError:clean(e.message||e,150)})}finally{busy=false}
  };
  return {
    async status(){const cs=await contextsFor();return {...publicState(),calendar:calendarFor(cs),modelReady:(await model.status()).ok===true}},
    async enable(enabled){
      if(typeof enabled!=='boolean')throw fail('Expected enabled true or false',400);
      await serial(async()=>{await quarantine();const old=state();if(old.enabled===enabled)return;const n=update({enabled,revision:old.revision+1,holdUntil:0});await deliver(n)});
      void tick();return publicState();
    },
    async stop(){
      await serial(async()=>{const old=state();if(!old.enabled)throw fail('AI Home is disabled');const cs=await contextsFor(),active=cs.find(c=>c.start<=clock()&&clock()<c.end)||cs[0];if(!active)throw fail('No scheduled night');const n=update({holdUntil:active.end,revision:old.revision+1});await deliver(n)});
      return publicState();
    },
    async regenerate(night){
      const cs=await contextsFor();if(!cs.slice(0,7).some(c=>c.night===night))throw fail('Select one of the upcoming seven nights',400);
      await serial(async()=>{const s=state();if(!s.plans.some(p=>p.night===night))throw fail('This show is still being prepared',409);if(s.regenerate?.[night])return;update({regenerate:{...s.regenerate,[night]:Math.max(1,clock())},status:'Regenerating '+night});retry.delete(night)});
      void tick();return publicState();
    },
    tick,publicState
  };
}
