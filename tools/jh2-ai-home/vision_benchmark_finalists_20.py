#!/usr/bin/env python3
"""Blind twenty-image classification benchmark for local JH2 vision models."""
import base64, hashlib, json, math, os, re, statistics, struct, subprocess, signal, threading, time, urllib.request, urllib.error, zlib
from pathlib import Path
MODEL=os.environ['MODEL']; OUT=Path(os.environ['RESULT_DIR']);OUT.mkdir(parents=True,exist_ok=True)
S=40; SCALE=6
BUDGET=float(os.environ.get('BENCHMARK_BUDGET','532.60'))
if not math.isfinite(BUDGET) or not 0<BUDGET<=532.60:raise ValueError('Invalid benchmark budget')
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
    if subject=='apple':
        if rect(x,y,19,3,21,12):return brown
        if polygon(x,y,[(21,8),(27,3),(34,5),(28,10)]):return green
        if circle(x,y,14,19,10) or circle(x,y,26,19,10) or ((x-20)/14)**2+((y-24)/12)**2<=1:
            return pink if circle(x,y,10,16,2) else red
    elif subject=='banana':
        if rect(x,y,31,5,34,10):return brown
        if circle(x,y,17,14,19) and not circle(x,y,19,7,18) and y>=7:return yellow
    elif subject=='carrot':
        if polygon(x,y,[(20,12),(8,4),(16,17)]) or polygon(x,y,[(20,13),(29,3),(25,18)]) or rect(x,y,19,3,22,14):return green
        if polygon(x,y,[(9,13),(30,13),(21,37)]):return brown if y in (19,25) and x<19 else orange
    elif subject=='ice cream cone':
        if circle(x,y,20,12,12):return pink if not circle(x,y,14,8,2) else white
        if polygon(x,y,[(9,20),(31,20),(20,37)]):return brown if (x+y)%7==0 or (x-y)%7==0 else orange
    elif subject=='cupcake':
        if circle(x,y,20,6,3):return red
        if circle(x,y,20,14,9) or circle(x,y,11,19,7) or circle(x,y,29,19,7):
            return white if (x*3+y*7)%19==0 else pink
        if polygon(x,y,[(7,22),(33,22),(29,35),(11,35)]):return yellow if x%5<2 else brown
    elif subject=='cactus':
        if rect(x,y,14,29,26,36) or rect(x,y,11,28,29,31):return brown
        if rect(x,y,17,6,23,29) or circle(x,y,20,6,3) or rect(x,y,8,12,13,22) or rect(x,y,12,19,18,23) or rect(x,y,27,10,32,19) or rect(x,y,23,16,29,20):return green
    elif subject=='palm tree':
        if rect(x,y,18,12,22,36):return brown
        for pts in [[(20,12),(4,6),(3,17),(12,13)],[(20,12),(8,2),(17,3),(22,10)],[(20,12),(31,2),(37,5),(28,12)],[(20,12),(36,12),(37,22),(29,17)],[(20,12),(10,14),(7,24),(17,20)],[(20,12),(30,16),(32,25),(23,20)]]:
            if polygon(x,y,pts):return green
    elif subject=='mountain':
        if polygon(x,y,[(3,33),(16,13),(28,33)]):return gray if y>22 else white
        if polygon(x,y,[(11,33),(26,5),(37,33)]):return blue if y>17 else white
    elif subject=='rainbow':
        r=math.hypot(x-20,y-31)
        if y<=31 and 7<=r<=18:return [red,orange,yellow,green,blue,purple][min(5,int((18-r)/2))]
    elif subject=='cloud':
        if circle(x,y,11,22,8) or circle(x,y,19,15,10) or circle(x,y,28,20,9) or rect(x,y,10,22,31,29):return white
    elif subject=='sun':
        if circle(x,y,20,20,9):return yellow
        for i in range(8):
            t=i*math.pi/4;u=(x-20)*math.cos(t)+(y-20)*math.sin(t);v=-(x-20)*math.sin(t)+(y-20)*math.cos(t)
            if 12<=u<=17 and abs(v)<=1:return yellow
    elif subject=='lightning bolt':
        if polygon(x,y,[(24,3),(8,22),(18,22),(14,37),(33,15),(22,15)]):return yellow
    elif subject=='spider':
        if circle(x,y,20,24,8) or circle(x,y,20,13,5):return gray if not (y==12 and x in (18,22)) else white
        for a in (-1,1):
            for i in range(4):
                pts=[(20+a*5,15+i*4),(20+a*(12+i%2*3),8+i*6),(20+a*18,12+i*7)]
                for (p,q),(r,t) in zip(pts,pts[1:]):
                    dx=r-p;dy=t-q;u=max(0,min(1,((x-p)*dx+(y-q)*dy)/(dx*dx+dy*dy)))
                    if math.hypot(x-p-u*dx,y-q-u*dy)<=.85:return gray
    elif subject=='turtle':
        if circle(x,y,32,18,5):return black if circle(x,y,34,16,1) else green
        if any(circle(x,y,a,b,4) for a,b in [(11,14),(24,12),(11,29),(25,29)]) or polygon(x,y,[(7,20),(2,24),(8,25)]):return green
        if ((x-18)/13)**2+((y-21)/10)**2<=1:return brown if (x+y)%8==0 or (x-y)%8==0 else green
    elif subject=='duck':
        if circle(x,y,28,11,7):return black if circle(x,y,30,9,1) else yellow
        if polygon(x,y,[(33,10),(39,13),(33,15)]):return orange
        if ((x-18)/15)**2+((y-24)/10)**2<=1:return orange if circle(x,y,16,24,6) else yellow
        if polygon(x,y,[(4,22),(1,13),(13,22)]):return yellow
    elif subject=='penguin':
        if circle(x,y,20,10,8):return white if circle(x,y,17,9,2) or circle(x,y,23,9,2) else gray
        if polygon(x,y,[(17,13),(23,13),(20,17)]):return orange
        if ((x-20)/8)**2+((y-25)/11)**2<=1:return white
        if ((x-20)/13)**2+((y-24)/13)**2<=1:return gray
        if rect(x,y,9,34,17,37) or rect(x,y,23,34,31,37):return orange
    elif subject=='guitar':
        if (circle(x,y,13,26,9) or circle(x,y,21,19,7)) and circle(x,y,19,22,3):return black
        if 9<=x<=36 and 4<=y<=32 and abs(x+y-40)<=1:return white
        if 23<=x<=35 and 4<=y<=18 and abs(x+y-40)<=3:return brown
        if circle(x,y,13,26,9) or circle(x,y,21,19,7):return orange
    elif subject=='scissors':
        if any(circle(x,y,a,b,6) and not circle(x,y,a,b,3) for a,b in [(11,30),(29,30)]):return red
        if polygon(x,y,[(12,26),(16,28),(34,4),(31,3)]) or polygon(x,y,[(28,26),(24,28),(6,4),(9,3)]):return gray
        if circle(x,y,20,17,2):return white
    elif subject=='padlock':
        if rect(x,y,16,23,24,28) or rect(x,y,19,27,21,33):return black
        if rect(x,y,7,18,33,35):return yellow
        if y<=20 and 8<=math.hypot(x-20,y-15)<=12:return gray
        if rect(x,y,8,15,12,20) or rect(x,y,28,15,32,20):return gray
    elif subject=='bicycle':
        for a in (9,30):
            if 7<=math.hypot(x-a,y-28)<=9:return gray
        for (p,q),(r,t) in [((9,28),(17,12)),((17,12),(22,28)),((22,28),(9,28)),((17,12),(27,13)),((27,13),(22,28)),((27,13),(30,28)),((27,13),(25,7)),((25,7),(32,7)),((14,11),(20,11))]:
            dx=r-p;dy=t-q;u=max(0,min(1,((x-p)*dx+(y-q)*dy)/(dx*dx+dy*dy)))
            if math.hypot(x-p-u*dx,y-q-u*dy)<=.9:return cyan
    return black
FIXTURES=[
 ('apple',r'\bapple\b'),('banana',r'\bbanana\b'),('carrot',r'\bcarrot\b'),
 ('ice cream cone',r'\b(ice\s*cream|gelato|soft serve)\b'),('cupcake',r'\b(cup\s*cake|muffin|fairy cake)\b'),
 ('cactus',r'\b(cactus|cacti|saguaro)\b'),('palm tree',r'\b(palm|coconut tree)\b'),
 ('mountain',r'\b(mountains?|peaks?)\b'),('rainbow',r'\brainbow\b'),('cloud',r'\bcloud\b'),
 ('sun',r'\b(sun|sunshine)\b'),('lightning bolt',r'\b(lightning|thunderbolt|electric bolt)\b'),
 ('spider',r'\b(spider|tarantula)\b'),('turtle',r'\b(turtle|tortoise)\b'),
 ('duck',r'\b(duck|duckling)\b'),('penguin',r'\bpenguin\b'),
 ('guitar',r'\b(guitar|ukulele)\b'),('scissors',r'\b(scissors|shears)\b'),
 ('padlock',r'\b(padlock|lock)\b'),('bicycle',r'\b(bicycle|bike|cycle)\b')]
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
assert len(FIXTURES)==20 and len(set(x[0] for x in FIXTURES))==20
if os.environ.get('FIXTURES_ONLY')=='1':
    hashes=[]
    for index,(expected,pattern) in enumerate(FIXTURES,1):
        raw=png(expected);sha=hashlib.sha256(raw).hexdigest()
        (OUT/f'{index:02d}.png').write_bytes(raw)
        hashes.append({'image':index,'expected':expected,'sha256':sha})
        assert re.search(pattern,expected,re.I),expected
    assert len(set(x['sha256'] for x in hashes))==20
    (OUT/'fixtures.json').write_text(json.dumps(hashes,indent=2))
    print('Verified 20 distinct fixture hashes',flush=True)
    raise SystemExit(0)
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
    print('ROUND3_BUDGET_SECONDS',BUDGET,flush=True)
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
            print('IMAGE',index,'of',len(FIXTURES),flush=True)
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
    report={'model':MODEL,'round':3,'speed_budget_seconds':BUDGET,'speed_cutoff':cutoff,'preload_seconds':preload_seconds,'processing_elapsed_seconds':processing_elapsed,'correct':sum(r['correct'] for r in rows),'total':len(FIXTURES),'completed':len(completed),'accuracy_pct':100*sum(r['correct'] for r in rows)/len(FIXTURES),'mean_seconds':round(statistics.mean(times),3) if times else None,'median_seconds':round(statistics.median(times),3) if times else None,'warm_mean_seconds':round(statistics.mean(warm),3) if warm else None,'total_attempt_seconds':round(sum(r.get('seconds',0) for r in rows),3),'minimum_available_MiB':minimum[0] if minimum[0]<10**9 else None,'minimum_swap_free_MiB':minimum[1] if minimum[1]<10**9 else None,'memory_abort':abort.is_set(),'images':rows}
    if cutoff:print('SPEED CUTOFF: candidate eliminated; partial accuracy is not a completed twenty-image score',flush=True)
    (OUT/'result.json').write_text(json.dumps(report,indent=2));print('FINAL_RESULT',json.dumps(report),flush=True)
    with open(os.environ['GITHUB_STEP_SUMMARY'],'a') as f:
        f.write('## '+MODEL+'\n\nSpeed cutoff: '+str(cutoff)+'; processing seconds: '+str(processing_elapsed)+'; cold preload seconds: '+str(preload_seconds)+'.\n\n'+str(report['correct'])+'/20 correct; '+str(report['completed'])+'/20 completed. Mean '+str(report['mean_seconds'])+' sec; warm mean '+str(report['warm_mean_seconds'])+' sec.\n\n| Image | Expected | Answer | Correct | Seconds |\n|---|---|---|---|---:|\n')
        for r in rows:f.write('| '+str(r['image'])+' | '+r['expected']+' | '+str(r.get('answer',r.get('error',''))).replace('|','/').replace('\n',' ')[:160]+' | '+str(r['correct'])+' | '+str(r.get('seconds','—'))+' |\n')
