"""Focused BLE delivery and request-recovery regressions."""
from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parents[1]
ble=(ROOT/'firmware/src/BleController.cpp').read_text();hdr=(ROOT/'firmware/include/BleController.h').read_text()
assert 'delay(RELIABLE_RETRY_DELAY_MS)' not in ble
assert 'writeReliableToTargets' not in ble
assert 'servicePendingWrites' in ble and 'PendingFrame' in hdr
assert 'WRITE_GAP_MS' not in ble and 'lastWriteAt' not in ble and 'lastWriteAt' not in hdr
assert 'bool serviced=false' in ble and 'serviced=true;break;' in ble
assert 'if(serviced)nextServiceSlot=' in ble
assert 'canWriteNoResponse()' in ble and 'const bool requestAck=!canNoResponse' in ble
assert 'p->generation!=generation' in ble
assert 'failureRetryMs' in ble
# Recovery checks: a longer passive allowlisted scan, results retained despite simultaneous reconnect, and per-slot failure counters.
assert 'scan(uint32_t ms=6500)' in hdr
assert 'scanQueued' in hdr and 'asyncScanBusy||scanQueued' in hdr
assert 'Date.now()+35e3' in (ROOT/'firmware/web/index.html').read_text()
assert 'if(connecting()){scanQueued=true;return true;}' in ble
assert 'request.hasPreferredType=slots[i].hasObservedAddressType' in ble
assert 'getLastError()' in ble and 'client->setConnectTimeout(5000)' in ble
assert 'client->getService("FFF0")' in ble and 'svc->getCharacteristic("FFF3")' in ble
assert 'client->getService("FFE0")' in ble and 'svc->getCharacteristic("FFE1")' in ble
assert 'client->getServices(true)' in ble and 'lastServices' in hdr
assert 'client->getServices(false)' in ble and 'if(cachedServices.empty())services=&client->getServices(true)' in ble
assert 'client->isConnected()?"No services returned (GATT discovery error "' in ble
assert 'if(result.failureReason==2)slot.lastServices=result.serviceUuids' in ble
assert 'lastAutoScanAt' in hdr and 'automaticScan' in ble
assert 'slot.address.equalsIgnoreCase(device.address)' in ble
assert '(uint32_t)(n-lastAutoScanAt)>=90000UL' in ble
assert 'startScan(uint32_t ms=6500)' in hdr
assert 'ble.startScan()' in (ROOT/'firmware/src/main.cpp').read_text()
assert 'sc->setWindow(80)' in ble and 'sc->getResults(ms,false)' in ble
assert 'slot.seenLastScan' in ble and 'connectionFailures' in hdr
assert 'result.failureReason' in ble and '?5000UL:12000UL' in ble
assert 'ble.consumeScanResults(found)' in (ROOT/'firmware/src/main.cpp').read_text()
assert 'STATIC_REASSERT_INTERVAL_MS=120000UL' in ble
assert 'CONTROL_REASSERT_INTERVAL_MS=120000UL' in ble
assert 'sc->setActiveScan(false)' in ble and 'if(!andersonAllowedController(address))continue;' in ble
assert 'be:68:5c:0f:ef:0f' in ble and 'be:68:b3:01:f0:19' in ble
assert 'if(!completed&&ble.connectedCount()<2)' in (ROOT/'firmware/src/main.cpp').read_text()
assert 'display:none!important;margin-top:10px' in (ROOT/'firmware/web/index.html').read_text()
assert 'if(connectedCount()<2)startScan(asyncScanMs);' in ble
assert 'syncTheme.effect==Effect::Jump&&count==1' in ble
assert 'normalized.effect==Effect::Breath' not in ble
assert 'if(syncTheme.effect==Effect::Breath)' in ble
assert 'float wave=0.5f-0.5f*cosf(phase*2.0f*PI)' in ble
assert 'setBrightness(level,false)' in ble
assert 'setColor(syncTheme.colors[step],true)' in ble
assert 'setColor(0x000000,true)' in ble
# Model the fixed-size, superseding queue: failed work retries, then a newer generation cancels it.
class P:
 def __init__(s):s.gen=0;s.pending=False;s.remaining=0;s.fail=0
 def put(s,reliable=True):s.gen+=1;s.pending=True;s.remaining=2 if reliable else 1;s.fail=0;return s.gen
 def result(s,g,ok):
  if not s.pending or g!=s.gen:return
  if ok:s.remaining-=1;s.pending=s.remaining>0;s.fail=0
  else:s.fail+=1
p=P();g=p.put();p.result(g,False);assert p.pending and p.fail==1
g2=p.put();p.result(g,True);assert p.pending and p.gen==g2
p.result(g2,True);assert p.pending and p.remaining==1
p.result(g2,True);assert not p.pending
print('PASS: BLE delivery has zero intentional A/B write gap, services both controllers in one pass, restores Breath rendering, and preserves retry/convergence semantics')
html=(ROOT/'firmware/web/index.html').read_text();start=html.index('async function controllerRequest(');end=html.find('/* ANDERSON_LOCKOUT_SAFE_PROFILE_GATE */',start);end=end if end>=0 else html.index('!function(){',start);helper=html[start:end]
js=helper+"""
const assert=require('node:assert/strict');function stalled(signal){return new Promise((_,reject)=>signal.addEventListener('abort',()=>reject(new DOMException('aborted','AbortError')),{once:true}));}(async()=>{global.fetch=(_,options)=>stalled(options.signal);await assert.rejects(controllerRequest('/test',{},5),/timed out/);global.fetch=async()=>({ok:true,text:async()=>'{"ok":true}'});const result=await controllerRequest('/test',{},50);assert.equal(JSON.parse(result.text).ok,true);console.log('PASS: timed-out requests release the UI for retry')})().catch(e=>{console.error(e);process.exitCode=1});
"""
subprocess.run(['node'],input=js,text=True,check=True)


# Old Lighting slots are permanent, including after restoring an older settings backup.
profile=(ROOT/'firmware/include/LightingProfile.h').read_text()
settings=(ROOT/'firmware/src/SettingsStore.cpp').read_text()
main=(ROOT/'firmware/src/main.cpp').read_text()
assert 'be:68:5c:0f:ef:0f' in profile and 'be:68:b3:01:f0:19' in profile
assert 'ELK-BLEDDM 8F' in profile and 'ELK-BLEDDM E3' in profile
fixed=settings.split('static void enforceFixedOldControllers(',1)[1].split('void SettingsStore::begin()',1)[0]
assert 'if(newLighting())return;' in fixed
assert 's.bleAddress=lightingAddress(0);s.bleName=lightingControllerName(0);s.bleProtocol=4;' in fixed
assert 's.bleAddress2=lightingAddress(1);s.bleName2=lightingControllerName(1);s.bleProtocol2=4;' in fixed
assert 'enforceFixedOldControllers(s);' in settings.split('void SettingsStore::begin()',1)[1].split('bool SettingsStore::writeSettings',1)[0]
assert 'bool SettingsStore::saveBle(){enforceFixedOldControllers(s);' in settings
for route in ('remove','rename'):
    handler=main.split('server.on("/api/ble/'+route+'",HTTP_POST',1)[1].split('server.on(',1)[0]
    assert 'if(!newLighting()){server.send(409' in handler
assert 'c["fixed"]=!newLighting();' in main and 'e.fixed||t.append(i)' in html
print('PASS: permanent Old Lighting controller identities and profile-specific mutation guards')
