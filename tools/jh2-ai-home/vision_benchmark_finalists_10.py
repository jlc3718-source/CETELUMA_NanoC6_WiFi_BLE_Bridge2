#!/usr/bin/env python3
"""Blind ten-image classification benchmark for local JH2 vision models."""
import base64, hashlib, json, math, os, re, statistics, struct, subprocess, signal, threading, time, urllib.request, urllib.error, zlib
from pathlib import Path
MODEL=os.environ['MODEL']; OUT=Path(os.environ['RESULT_DIR']);OUT.mkdir(parents=True,exist_ok=True)
S=40; SCALE=6
BUDGET=float(os.environ.get('BENCHMARK_BUDGET','266.30'))
if not math.isfinite(BUDGET) or not 0<BUDGET<=266.30:raise ValueError('Invalid benchmark budget')
OPTIONS={'num_ctx':4096,'num_batch':256,'num_thread':2,'num_predict':48,'temperature':0,'seed':42,'use_mmap':True}
class SpeedLimit(TimeoutError):pass
def deadline_alarm(signum,frame):raise SpeedLimit(f'{BUDGET:.3f}-second model processing budget exhausted')
signal.signal(signal.SIGALRM,deadline_alarm)
black=(0,0,0); red=(245,25,35); green=(20,215,50); white=(245,245,245); yellow=(255,215,25); blue=(30,95,245); orange=(255,125,0); brown=(140,85,25)
def circle(x,y,a,b,r):return (x-a)**2+(y-b)**2<=r*r
def rect(x,y,a,b,c,d):return a<=x<=c and b<=y<=d
def polygon(x,y,points):
    inside=False
    for i,(a,b) in enumerate(points):
        c,d=points[i-1]
        if (b>y)!=(d>y) and x<(c-a)*(y-b)/(d-b)+a:inside=not inside
    return inside
# Fresh, deterministic 40x40 pixel-art objects. No labels or filenames are sent to the model.
purple=(175,60,235); cyan=(30,215,235); pink=(255,120,180); gray=(170,180,190)
def pixel(subject,x,y):
    if subject=='umbrella':
        if rect(x,y,19,15,21,32) or (y>=28 and 4<=math.hypot(x-16,y-29)<=6):return gray
        if y<=20 and ((x-20)/17)**2+((y-20)/15)**2<=1:
            return red if x<14 or x>26 else yellow
    elif subject=='sailboat':
        if polygon(x,y,[(5,28),(35,28),(29,35),(11,35)]):return brown
        if rect(x,y,19,4,20,28):return gray
        if polygon(x,y,[(17,5),(17,25),(3,25)]):return white
        if polygon(x,y,[(22,8),(22,25),(35,25)]):return red
        if y in (36,38) and (x+y)%9<6:return blue
    elif subject=='fish':
        if circle(x,y,29,17,2):return black
        if polygon(x,y,[(11,20),(2,9),(2,31)]):return orange
        if polygon(x,y,[(17,11),(19,5),(26,12)]):return yellow
        if ((x-22)/15)**2+((y-20)/10)**2<=1:return orange if x<28 else yellow
    elif subject=='butterfly':
        if rect(x,y,19,12,21,31) or (y<=12 and y>=5 and abs(abs(x-20)-(12-y)*.7)<1):return white
        if circle(x,y,10,14,8) or circle(x,y,30,14,8):return purple
        if circle(x,y,12,27,7) or circle(x,y,28,27,7):return pink
        if circle(x,y,20,10,3):return white
    elif subject=='house':
        if rect(x,y,18,25,24,35):return brown
        if rect(x,y,10,20,15,25) or rect(x,y,26,20,31,25):return cyan
        if rect(x,y,7,17,33,35):return yellow
        if polygon(x,y,[(3,18),(20,4),(37,18)]):return red
        if rect(x,y,28,6,32,14):return brown
    elif subject=='bell':
        if circle(x,y,20,32,4):return orange
        if circle(x,y,20,7,4) and not circle(x,y,20,7,2):return yellow
        if rect(x,y,7,27,33,30):return yellow
        if 10<=y<=28 and abs(x-20)<=6+(y-10)*.28:return yellow
        if circle(x,y,20,12,6):return yellow
    elif subject=='mushroom':
        if rect(x,y,17,19,23,35) or circle(x,y,20,33,4):return white
        if y<=20 and ((x-20)/16)**2+((y-20)/15)**2<=1:
            if any(circle(x,y,a,b,r) for a,b,r in [(13,15,3),(25,10,3),(29,18,2)]):return white
            return red
    elif subject=='rocket':
        if circle(x,y,20,16,4):return cyan
        if polygon(x,y,[(20,3),(26,12),(14,12)]):return red
        if rect(x,y,14,12,26,28):return white
        if polygon(x,y,[(14,20),(7,32),(14,30)]) or polygon(x,y,[(26,20),(33,32),(26,30)]):return red
        if polygon(x,y,[(16,29),(24,29),(20,38)]):return orange
        if rect(x,y,19,30,21,34):return yellow
    elif subject=='snowflake':
        dx=x-20;dy=y-20;r=math.hypot(dx,dy)
        for i in range(6):
            theta=i*math.pi/3
            u=dx*math.cos(theta)+dy*math.sin(theta);v=-dx*math.sin(theta)+dy*math.cos(theta)
            if 0<=u<=16 and abs(v)<=.85:return cyan
            if 7<=u<=13 and abs(abs(v)-(u-7))<=.85:return cyan
        if r<=2:return white
    elif subject=='key':
        if circle(x,y,12,12,8) and not circle(x,y,12,12,4):return yellow
        if rect(x,y,17,10,35,14) or rect(x,y,27,14,30,20) or rect(x,y,33,14,35,19):return yellow
    return black
FIXTURES=[
 ('umbrella',r'\b(umbrella|parasol)\b'),
 ('sailboat',r'\b(sail\s*boat|sailing\s*(boat|ship)|boat|ship|yacht)\b'),
 ('fish',r'\b(fish|goldfish|clownfish|tropical fish)\b'),
 ('butterfly',r'\bbutterfly\b'),
 ('house',r'\b(house|home|cottage|cabin)\b'),
 ('bell',r'\b(bell|jingle bell)\b'),
 ('mushroom',r'\b(mushroom|toadstool)\b'),
 ('rocket',r'\b(rocket|spaceship|space shuttle|spacecraft)\b'),
 ('snowflake',r'\b(snow\s*flake|ice crystal)\b'),
 ('key',r'\bkey\b')]
def png(subject):
    def chunk(t,d):return struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d)&0xffffffff)
    pixels=[[pixel(subject,x,y) for x in range(S)] for y in range(S)]
    raw=b''.join(b'\0'+bytes(v for x in range(S*SCALE) for v in pixels[y//SCALE][x//SCALE]) for y in range(S*SCALE))
    return b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',S*SCALE,S*SCALE,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(raw))+chunk(b'IEND',b'')
def request(path,payload,timeout=30):
    return urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:11434'+path,data=json.dumps(payload).encode(),headers={'Content-Type':'application/json'}),timeout=timeout)
def read_mem():
    with open('/proc/meminfo') as f:return {l.split(':')[0]:int(l.split()[1])//1024 for l in f if l.startswith(('MemAvailable:','SwapFree:'))}
minimum=[10**9,10**9]; stop=threading.Event(); abort=threading.Event()
def unload():
    subprocess.run(['sudo','-n','docker','exec','jh2-ai-llm','ollama','stop',MODEL],timeout=30,check=False,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
def guard():
    low=0
    while not stop.wait(3):
        d=read_mem();minimum[0]=min(minimum[0],d['MemAvailable']);minimum[1]=min(minimum[1],d['SwapFree'])
        low=low+1 if d['MemAvailable']<800 or d['SwapFree']<2048 else 0
        if low>=5:
            abort.set();print('MEMORY SAFETY ABORT',d,flush=True);unload();return
def label_answer(text):
    text=text.strip()
    try:
        obj=json.loads(text)
        if isinstance(obj,dict):return str(obj.get('object',obj.get('label',text)))
    except ValueError:pass
    return text
def infer(image,thinking):
    p={'model':MODEL,'prompt':'What is the single main object in this pixel artwork? Respond with just its short common object name. Do not list alternatives or explain.','images':[base64.b64encode(image).decode()],'stream':True,'keep_alive':'5m','options':OPTIONS.copy()}
    if thinking:p['think']=False
    t=time.monotonic();first=None;answer='';last={}
    try:
        with request('/api/generate',p,timeout=240) as r:
            for line in r:
                v=json.loads(line)
                if abort.is_set() or time.monotonic()-t>300:raise TimeoutError('safety or per-image deadline')
                if v.get('error'):raise RuntimeError(v['error'])
                token=v.get('response','')
                if token and first is None:first=time.monotonic()-t
                answer+=token
                if v.get('done'):last=v;break
    except urllib.error.HTTPError as e:raise RuntimeError(e.read(4096).decode('utf8','replace'))
    if not last.get('done') or not answer.strip():raise RuntimeError('no completed answer')
    d={'answer':label_answer(answer),'seconds':round(time.monotonic()-t,3),'first_token_s':round(first,3) if first is not None else None,'load_s':round(last.get('load_duration',0)/1e9,3),'prompt_tokens':last.get('prompt_eval_count'),'generated_tokens':last.get('eval_count'),'inference_s':round((last.get('prompt_eval_duration',0)+last.get('eval_duration',0))/1e9,3)}
    return d
rows=[]; fatal=None; cutoff=False; preload_seconds=None; processing_start=None; processing_elapsed=None
try:
    with request('/api/show',{'model':MODEL}) as r:info=json.load(r)
    caps=info.get('capabilities',[])
    print('Model metadata',json.dumps({'model':MODEL,'capabilities':caps,'details':info.get('details')}),flush=True)
    if 'vision' not in caps:raise RuntimeError('model does not advertise vision')
    th=threading.Thread(target=guard,daemon=True);th.start()
    # Cold loading is separate from the adaptive processing budget.
    t0=time.monotonic()
    try:
        with request('/api/generate',{'model':MODEL,'prompt':'','stream':False,'keep_alive':'5m','options':OPTIONS.copy()},timeout=300) as r:
            preload=json.load(r)
            if preload.get('error'):raise RuntimeError(preload['error'])
            if not preload.get('done'):raise RuntimeError('preload did not complete')
    except urllib.error.HTTPError as e:raise RuntimeError(e.read(4096).decode('utf8','replace'))
    preload_seconds=round(time.monotonic()-t0,3)
    print('PRELOAD_SECONDS',preload_seconds,flush=True)
    print('ROUND2_BUDGET_SECONDS',BUDGET,flush=True)
    processing_start=time.monotonic()
    for index,(expected,pattern) in enumerate(FIXTURES,1):
        remaining=BUDGET-(time.monotonic()-processing_start)
        if remaining<=0:
            cutoff=True;break
        if abort.is_set():break
        image=png(expected); start=time.monotonic()
        row={'image':index,'expected':expected,'sha256':hashlib.sha256(image).hexdigest(),'correct':False}
        if abort.is_set():row['error']='not attempted: memory safety abort'
        else:
            print('IMAGE',index,'of 10',flush=True)
            try:
                remaining=BUDGET-(time.monotonic()-processing_start)
                if remaining<=0:raise SpeedLimit('processing budget exhausted')
                signal.setitimer(signal.ITIMER_REAL,remaining)
                try:row.update(infer(image,'thinking' in caps))
                finally:signal.setitimer(signal.ITIMER_REAL,0)
                ans=row['answer']
                # Only score a concise unambiguous response; no credit for a list of alternatives.
                row['correct']=bool(re.search(pattern,ans,re.I)) and len(ans.split())<=12 and not re.search(r'\b(or|maybe|possibly|could be)\b',ans,re.I)
            except SpeedLimit as e:
                cutoff=True
                row.update(error=str(e),seconds=round(time.monotonic()-start,3))
            except Exception as e:
                row.update(error=str(e),seconds=round(time.monotonic()-start,3))
                if time.monotonic()-processing_start>=BUDGET:cutoff=True
        rows.append(row);print(json.dumps(row),flush=True)
        (OUT/'partial.json').write_text(json.dumps(rows,indent=2))
        if time.monotonic()-processing_start>=BUDGET:cutoff=True
        if cutoff or abort.is_set():break
finally:
    signal.setitimer(signal.ITIMER_REAL,0)
    if processing_start is not None:processing_elapsed=round(time.monotonic()-processing_start,3)
    stop.set()
    if 'th' in locals():th.join(4)
    try:unload()
    except Exception:pass
    for index,(expected,_) in enumerate(FIXTURES,1):
        if index>len(rows):rows.append({'image':index,'expected':expected,'correct':False,'error':'not attempted: speed cutoff' if cutoff else 'not attempted'})
    completed=[r for r in rows if 'answer' in r]; times=[r['seconds'] for r in completed]; warm=[r['seconds'] for r in completed if r['image']>1]
    report={'model':MODEL,'round':2,'speed_budget_seconds':BUDGET,'speed_cutoff':cutoff,'preload_seconds':preload_seconds,'processing_elapsed_seconds':processing_elapsed,'correct':sum(r['correct'] for r in rows),'total':10,'completed':len(completed),'accuracy_pct':10*sum(r['correct'] for r in rows),'mean_seconds':round(statistics.mean(times),3) if times else None,'median_seconds':round(statistics.median(times),3) if times else None,'warm_mean_seconds':round(statistics.mean(warm),3) if warm else None,'total_attempt_seconds':round(sum(r.get('seconds',0) for r in rows),3),'minimum_available_MiB':minimum[0] if minimum[0]<10**9 else None,'minimum_swap_free_MiB':minimum[1] if minimum[1]<10**9 else None,'memory_abort':abort.is_set(),'images':rows}
    if cutoff:print('SPEED CUTOFF: candidate eliminated; partial accuracy is not a completed ten-image score',flush=True)
    (OUT/'result.json').write_text(json.dumps(report,indent=2));print('FINAL_RESULT',json.dumps(report),flush=True)
    with open(os.environ['GITHUB_STEP_SUMMARY'],'a') as f:
        f.write('## '+MODEL+'\n\nSpeed cutoff: '+str(cutoff)+'; processing seconds: '+str(processing_elapsed)+'; cold preload seconds: '+str(preload_seconds)+'.\n\n'+str(report['correct'])+'/10 correct; '+str(report['completed'])+'/10 completed. Mean '+str(report['mean_seconds'])+' sec; warm mean '+str(report['warm_mean_seconds'])+' sec.\n\n| Image | Expected | Answer | Correct | Seconds |\n|---|---|---|---|---:|\n')
        for r in rows:f.write('| '+str(r['image'])+' | '+r['expected']+' | '+str(r.get('answer',r.get('error',''))).replace('|','/').replace('\n',' ')[:160]+' | '+str(r['correct'])+' | '+str(r.get('seconds','—'))+' |\n')
