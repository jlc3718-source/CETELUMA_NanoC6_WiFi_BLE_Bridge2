import assert from 'node:assert/strict';
import {test} from 'node:test';
import {createAutonomous,creativePlan,calendarObservances,validatedPlan,pertinentPalette,animateArt,closeLoop,decodeGif40} from './ai_home_autonomous.mjs';

const now=Date.UTC(2026,11,1,0,0);
const ctx={night:'2026-11-30',start:now-3600000,end:now+21600000,brightness:67,candidates:[{id:'christmas',name:'Christmas season',subject:'Christmas tree',priority:80}]};
const answer={eventId:'christmas',theme:'Christmas',colors:['#ff0000','#00ff00'],effect:'Flow1',pattern:'Mirror',speed:3,subject:'Christmas tree',motion:'Gentle glow',explanation:'Christmas season'};
const model={model:'test',status:async()=>({ok:true}),completion:async()=>({choices:[{message:{content:JSON.stringify(answer)}}]})};
const sha='a'.repeat(64);
test('AI plans a real event and validates lighting colors, pattern and supported effect',async()=>{
 const p=await creativePlan(ctx,model);
 assert.equal(p.eventId,'christmas');assert.equal(p.scene.brightness,67);assert.deepEqual(p.scene.colors,[0xff0000,0x00ff00,0xff0000]);
 assert.throws(()=>validatedPlan({...answer,eventId:'invented'},ctx));
 assert.throws(()=>validatedPlan({...answer,colors:['red','green']},ctx));
 assert.ok(calendarObservances({year:2026,month:10,day:5}).some(x=>x.id==='observance-breast-cancer'));
});
test('40x40 animation closes seamlessly, has actual motion and fits frame limits',()=>{
 const s={background:'#000000',shapes:[{type:'ellipse',cx:20,cy:20,rx:8,ry:8,color:'#ff0000'}]};
 const a=closeLoop([animateArt(s,{motion:'glow',colors:['#ff0000','#00ff00']})]);
 assert.ok(a.frames.length<=24);assert.equal(a.frames[0],a.frames.at(-1));assert.ok(new Set(a.frames).size>1);
 assert.ok(a.frames.every(f=>Buffer.from(f,'base64').length===6400));assert.throws(()=>decodeGif40(Buffer.from('not GIF')));
});
const prepared=(name='Tree',sha256=sha)=>({sha256,name,source:'Library',animationPreview:['frame1','frame2'],animationDelays:[180,180]});
test('seven nights prepared while disabled, enable and disable retain all shows',async()=>{
 let s,published=[],seq=0;const cs=Array.from({length:30},(_,i)=>({...ctx,night:new Date(now+(i-1)*86400000).toISOString().slice(0,10),start:ctx.start+i*86400000,end:ctx.end+i*86400000}));
 const c=createAutonomous({read:()=>s,write:v=>{s=v},context:async()=>cs,prepare:async()=>prepared('Art '+(++seq),String(seq).padStart(64,'a')),publish:async v=>published.push(structuredClone(v)),clock:()=>now,model});
 for(let i=0;i<7;i++)await c.tick();
 assert.equal(s.enabled,false);assert.equal(s.plans.length,7);assert.equal(new Set(s.plans.map(p=>p.assetSha)).size,7);assert.equal((await c.status()).calendar.length,30);
 assert.equal(published.at(-1).enabled,false);await c.enable(true);await c.stop();assert.equal(s.holdUntil,ctx.end);
 await c.enable(false);assert.equal(s.plans.length,7);assert.equal(published.at(-1).enabled,false);
});
test('regeneration replaces only one night and retains the old show until ready',async()=>{
 let s,seq=0;const cs=[ctx,{...ctx,night:'2026-12-01',start:ctx.start+86400000,end:ctx.end+86400000}];
 const m={...model,completion:async({messages})=>({choices:[{message:{content:JSON.stringify(JSON.parse(messages[1].content).rejected?{...answer,subject:'Snowman',colors:['#ffffff','#0000ff']}:answer)}}]})};
 const c=createAutonomous({read:()=>s,write:v=>s=v,context:async()=>cs,prepare:async()=>prepared('Art '+seq,String(++seq).repeat(64)),publish:async()=>{},clock:()=>now,model:m});
 await c.tick();await c.tick();const other=s.plans[1].assetSha,old=s.plans[0].assetSha;
 await c.regenerate(ctx.night);for(let i=0;i<40&&s.regenerate[ctx.night];i++)await new Promise(r=>setTimeout(r,5));
 assert.notEqual(s.plans[0].assetSha,old);assert.equal(s.plans[1].assetSha,other);assert.equal(s.enabled,false);
});
test('disabling during planning allows preparation but never grants playback authority',async()=>{
 let s,resolve;const p=new Promise(r=>resolve=r),published=[];
 const c=createAutonomous({read:()=>s,write:v=>s=v,context:async()=>[ctx],prepare:async()=>prepared(),publish:async v=>published.push(v),clock:()=>now,model:{...model,completion:()=>p}});
 const running=c.tick();await c.enable(true);await c.enable(false);resolve({choices:[{message:{content:JSON.stringify(answer)}}]});await running;
 assert.equal(s.enabled,false);assert.equal(s.plans.length,1);assert.equal(published.at(-1).enabled,false);
});

test('uniform artwork still yields a valid moving loop',()=>{
 for(const background of ['#000000','#ffffff','#ff0000']){
  const scene={background,shapes:[{type:'ellipse',cx:20,cy:20,rx:8,ry:8,color:background}]};
  const a=closeLoop([animateArt(scene,{motion:'static',colors:['#ff0000','#00ff00']})]);
  assert.ok(new Set(a.frames).size>1);assert.equal(a.frames[0],a.frames.at(-1));
 }
});

test('holiday-specific palettes contain required colors and exclude unrelated colors',()=>{
 const p=validatedPlan({...answer,colors:['#ff69b4','#3498db','#e88333']},ctx);
 assert.ok(pertinentPalette(p,p.colors));assert.ok(!p.colors.includes('#ff69b4'));assert.ok(!p.colors.includes('#3498db'));
 for(const [id,name,colors] of [['observance-breast-cancer','Breast Cancer Awareness Month',['#ff69b4','#ffffff']],['observance-independence','Independence Day',['#ff0000','#ffffff','#0055ff']],['observance-halloween','Halloween',['#ff6600','#800080']]]){
   const c={...ctx,candidates:[{id,name}]},subject=id==='observance-breast-cancer'?'Pink ribbon':id==='observance-independence'?'American flag':'Jack-o-lantern',q=validatedPlan({...answer,eventId:id,theme:name,subject,colors:['#123456','#abcdef']},c);assert.ok(pertinentPalette(q,q.colors));assert.ok(pertinentPalette({id,name},colors));
 }
});
test('duplicate existing animation is automatically replaced without changing other night',async()=>{
 const p=validatedPlan(answer,ctx),other={...ctx,night:'2026-12-01',start:ctx.start+86400000,end:ctx.end+86400000};
 let s={enabled:false,revision:0,plans:[{...p,assetSha:sha,catalogVersion:4,artwork:'Repeated tree',artworkId:'tree',animationPreview:['x','y']},{...p,night:other.night,start:other.start,end:other.end,assetSha:sha,catalogVersion:4,artwork:'Repeated tree',artworkId:'tree',animationPreview:['x','y']}]};
 const c=createAutonomous({read:()=>s,write:v=>s=v,context:async()=>[ctx,other],prepare:async p=>{assert.ok(p.excludeAssetShas.includes(sha));assert.ok(p.excludeArtworkIds.includes('tree'));return prepared('Snowman','b'.repeat(64))},publish:async()=>{},clock:()=>now,model});
 await c.tick();assert.equal(s.plans[0].assetSha,sha);assert.equal(s.plans[1].assetSha,'b'.repeat(64));assert.equal(s.enabled,false);
});

test('source fingerprints from prior nights are excluded and retained in new plans',async()=>{
 const p=validatedPlan(answer,ctx),next={...ctx,night:'2026-12-01',start:ctx.start+86400000,end:ctx.end+86400000};
 let s={enabled:false,revision:0,plans:[{...p,catalogVersion:4,assetSha:sha,artwork:'Tree',artworkId:'tree',sourceHashes:['raw-tree'],libraries:['Funimada'],animationPreview:['x','y']}]};
 const c=createAutonomous({read:()=>s,write:v=>s=v,context:async()=>[ctx,next],prepare:async p=>{assert.deepEqual(p.excludeSourceHashes,['raw-tree']);assert.equal(p.sourceUsage.Funimada,1);return {...prepared('Snowman','c'.repeat(64)),sourceHashes:['raw-snowman'],libraries:['SmartDawn','Internet Art'],catalogVersion:4}},publish:async()=>{},clock:()=>now,model});
 await c.tick();assert.deepEqual(s.plans[1].libraries,['SmartDawn','Internet Art']);assert.deepEqual(s.plans[1].sourceHashes,['raw-snowman']);
});

test('excluded saved SmartDawn plans are withdrawn before publication and replaced while disabled',async()=>{
 const p=validatedPlan(answer,ctx),bad={...p,assetSha:sha,catalogVersion:4,artwork:'Funimada tree / SmartDawn E-61',artworkIds:['factory-61'],animationPreview:['x','y']};
 let s={enabled:false,revision:21,publishedRevision:21,plans:[bad]},published=[];
 const c=createAutonomous({read:()=>s,write:v=>s=v,context:async()=>[ctx],prepare:async()=>prepared('Allowed tree','b'.repeat(64)),publish:async v=>published.push(structuredClone(v)),clock:()=>now,model});
 await c.tick();
 assert.equal(published[0].plans.length,0);assert.equal(published[0].revision,22);
 assert.equal(s.plans[0].assetSha,'b'.repeat(64));assert.equal(s.enabled,false);
 assert.ok(published.every(v=>v.plans.every(p=>!p.artwork.includes('E-61'))));
});

test('off-season subject is rejected even with valid selected event and colors',()=>{
 assert.throws(()=>validatedPlan({...answer,subject:'Happy Mother’s Day'},ctx),/Off-season/);
 assert.throws(()=>validatedPlan({...answer,subject:'Easter bunny'},ctx),/Off-season/);
});
test('obsolete catalog plans and excluded screen tests remain quarantined',async()=>{
 const p=validatedPlan(answer,ctx);let s={enabled:false,revision:1,publishedRevision:1,plans:[{...p,assetSha:sha,catalogVersion:3,artwork:'Tree',animationPreview:['x','y']}]},published=[];
 const c=createAutonomous({read:()=>s,write:v=>s=v,context:async()=>[ctx],prepare:async()=>prepared('Christmas tree','b'.repeat(64)),publish:async v=>published.push(v),clock:()=>now,model});
 await c.tick();assert.equal(published[0].plans.length,0);assert.equal(s.plans[0].catalogVersion,4);assert.equal(s.plans[0].assetSha,'b'.repeat(64));
});
