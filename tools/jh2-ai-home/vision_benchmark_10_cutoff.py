#!/usr/bin/env python3
"""Blind ten-image classification benchmark for local JH2 vision models."""
import base64, hashlib, json, math, os, re, statistics, struct, subprocess, signal, threading, time, urllib.request, urllib.error, zlib
from pathlib import Path
MODEL=os.environ['MODEL']; OUT=Path(os.environ['RESULT_DIR']);OUT.mkdir(parents=True,exist_ok=True)
S=40; SCALE=6
BUDGET=266.30
OPTIONS={'num_ctx':4096,'num_batch':256,'num_thread':2,'num_predict':48,'temperature':0,'seed':42,'use_mmap':True}
class SpeedLimit(TimeoutError):pass
def deadline_alarm(signum,frame):raise SpeedLimit('266.30-second model processing budget exhausted')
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
def pixel(subject,x,y):
    if subject=='christmas tree':
        if rect(x,y,18,29,22,36):return brown
        for a,b,r in [(4,16,9),(11,24,13),(18,31,17)]:
            if a<=y<=b and abs(x-20)<=r*(y-a)/(b-a):return green
    elif subject=='flower':
        if circle(x,y,20,14,4):return yellow
        if any(circle(x,y,a,b,5) for a,b in [(20,6),(28,14),(20,22),(12,14)]):return red
        if rect(x,y,19,18,21,36):return green
        if polygon(x,y,[(20,29),(9,25),(10,33),(20,34)]) or polygon(x,y,[(21,31),(31,23),(30,31),(21,35)]):return green
    elif subject=='snowman':
        if rect(x,y,13,8,27,9) or rect(x,y,16,3,24,8):return blue
        if y==14 and x in (17,23):return black
        if rect(x,y,20,16,24,17):return orange
        if x==20 and y in (25,29,33):return black
        if circle(x,y,20,15,7) or circle(x,y,20,28,10):return white
    elif subject=='heart':
        if circle(x,y,13,13,9) or circle(x,y,27,13,9) or polygon(x,y,[(4,16),(36,16),(20,35)]):return red
    elif subject=='pumpkin':
        if rect(x,y,18,3,22,9):return green
        if polygon(x,y,[(10,14),(16,19),(10,22)]) or polygon(x,y,[(30,14),(24,19),(30,22)]) or rect(x,y,13,27,27,29):return black
        if ((x-20)/16)**2+((y-22)/14)**2<=1:return orange
    elif subject=='star':
        pts=[(20+17*math.sin(i*math.pi/5)*(1 if i%2==0 else .43),20-17*math.cos(i*math.pi/5)*(1 if i%2==0 else .43)) for i in range(10)]
        if polygon(x,y,pts):return yellow
    elif subject=='gift box':
        if rect(x,y,17,10,22,34) or rect(x,y,7,19,33,23):return yellow
        if rect(x,y,8,14,32,34) or rect(x,y,6,12,34,17):return red
        if polygon(x,y,[(20,12),(10,5),(10,11)]) or polygon(x,y,[(20,12),(30,5),(30,11)]):return yellow
    elif subject=='candy cane':
        if rect(x,y,23,13,29,35) or (y<=17 and 6<=math.hypot(x-19,y-16)<=12) or rect(x,y,7,16,13,21):
            return red if ((x+y)//5)%2==0 else white
    elif subject=='crescent moon':
        if circle(x,y,18,20,15) and not circle(x,y,26,14,15):return yellow
    elif subject=='american flag':
        if rect(x,y,4,9,35,30):
            if rect(x,y,4,9,16,20):return white if x in (6,10,14) and y in (11,15,19) else blue
            return red if ((y-9)//2)%2==0 else white
    return black
FIXTURES=[
 ('christmas tree',r'\b(tree|fir|pine|evergreen|conifer)\b'),('flower',r'\b(flower|blossom|bloom|daisy|tulip|poppy|plant|rose)\b'),
 ('snowman',r'\b(snow\s?man|snow\s?person)\b'),('heart',r'\bheart\b'),('pumpkin',r'\b(pumpkin|jack[\s-]*o['’\s-]*lantern)\b'),
 ('star',r'\bstar\b'),('gift box',r'\b(gift|present|parcel|package)\b'),('candy cane',r'\b(candy\s*cane|peppermint\s*(stick|cane)|striped\s*cane)\b'),
 ('crescent moon',r'\b(moon|crescent)\b'),('american flag',r'\b(flag|stars and stripes|american flag|us flag)\b')]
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
    # Cold load is tracked separately because the 26.63-second baseline is warm.
    t0=time.monotonic()
    with request('/api/generate',{'model':MODEL,'prompt':'','stream':False,'keep_alive':'5m','options':OPTIONS.copy()},timeout=300) as r:
        preload=json.load(r)
        if preload.get('error'):raise RuntimeError(preload['error'])
        if not preload.get('done'):raise RuntimeError('preload did not complete')
    preload_seconds=round(time.monotonic()-t0,3)
    print('PRELOAD_SECONDS',preload_seconds,flush=True)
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
    report={'model':MODEL,'speed_budget_seconds':BUDGET,'speed_cutoff':cutoff,'preload_seconds':preload_seconds,'processing_elapsed_seconds':processing_elapsed,'correct':sum(r['correct'] for r in rows),'total':10,'completed':len(completed),'accuracy_pct':10*sum(r['correct'] for r in rows),'mean_seconds':round(statistics.mean(times),3) if times else None,'median_seconds':round(statistics.median(times),3) if times else None,'warm_mean_seconds':round(statistics.mean(warm),3) if warm else None,'total_attempt_seconds':round(sum(r.get('seconds',0) for r in rows),3),'minimum_available_MiB':minimum[0] if minimum[0]<10**9 else None,'minimum_swap_free_MiB':minimum[1] if minimum[1]<10**9 else None,'memory_abort':abort.is_set(),'images':rows}
    if cutoff:print('SPEED CUTOFF: candidate eliminated; partial accuracy is not a completed ten-image score',flush=True)
    (OUT/'result.json').write_text(json.dumps(report,indent=2));print('FINAL_RESULT',json.dumps(report),flush=True)
    with open(os.environ['GITHUB_STEP_SUMMARY'],'a') as f:
        f.write('## '+MODEL+'\n\nSpeed cutoff: '+str(cutoff)+'; processing seconds: '+str(processing_elapsed)+'; cold preload seconds: '+str(preload_seconds)+'.\n\n'+str(report['correct'])+'/10 correct; '+str(report['completed'])+'/10 completed. Mean '+str(report['mean_seconds'])+' sec; warm mean '+str(report['warm_mean_seconds'])+' sec.\n\n| Image | Expected | Answer | Correct | Seconds |\n|---|---|---|---|---:|\n')
        for r in rows:f.write('| '+str(r['image'])+' | '+r['expected']+' | '+str(r.get('answer',r.get('error',''))).replace('|','/').replace('\n',' ')[:160]+' | '+str(r['correct'])+' | '+str(r.get('seconds','—'))+' |\n')
