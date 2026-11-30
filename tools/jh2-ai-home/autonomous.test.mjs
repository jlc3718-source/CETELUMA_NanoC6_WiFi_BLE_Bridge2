import assert from 'node:assert/strict';
import {test} from 'node:test';
import {createAutonomous,creativePlan,calendarObservances,validatedPlan,animateArt,closeLoop,decodeGif40} from './ai_home_autonomous.mjs';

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
test('enable, plan, stop tonight, future plan, disable: independent durable state',async()=>{
 let s, published=[],time=now;
 const c=createAutonomous({read:()=>s,write:v=>{s=v},context:async()=>[ctx,{...ctx,night:'2026-12-01',start:ctx.start+86400000,end:ctx.end+86400000}],prepare:async()=>({sha256:sha,name:'Tree',source:'Library'}),publish:async v=>{published.push(structuredClone(v))},clock:()=>time,model});
 assert.equal((await c.status()).enabled,false);
 await c.enable(true);
 for(let i=0;i<30&&!s.plans.length;i++)await new Promise(r=>setTimeout(r,5));
 assert.equal(s.plans[0].assetSha,sha);await c.stop();assert.equal(s.holdUntil,ctx.end);
 await c.tick();assert.ok(s.plans.some(p=>p.night==='2026-12-01'));
 await c.enable(false);assert.equal(s.enabled,false);assert.equal(s.plans.length,0);assert.equal(published.at(-1).enabled,false);
});
test('disable while model is thinking cannot commit or play stale plan',async()=>{
 let s,resolve,prepared=0;const p=new Promise(r=>{resolve=r});
 const c=createAutonomous({read:()=>s,write:v=>{s=v},context:async()=>[ctx],prepare:async()=>{prepared++;return {sha256:sha}},publish:async()=>{},clock:()=>now,model:{...model,completion:()=>p}});
 await c.enable(true);await c.enable(false);resolve({choices:[{message:{content:JSON.stringify(answer)}}]});
 await new Promise(r=>setTimeout(r,20));assert.equal(prepared,0);assert.equal(s.enabled,false);assert.equal(s.plans.length,0);
});
