#include "SettingsStore.h"
#include <ArduinoJson.h>
#include "WledState.h"

static bool putStringChecked(Preferences& p,const char* key,const String& value){String old=p.getString(key,"__ANDERSON_MISSING__");if(old==value)return true;p.putString(key,value);return p.getString(key,"__ANDERSON_VERIFY__")==value;}
static bool putUShortChecked(Preferences& p,const char* key,uint16_t value){if(p.getUShort(key,(uint16_t)(value^0xFFFF))==value)return true;return p.putUShort(key,value)>0&&p.getUShort(key,(uint16_t)(value^0xFFFF))==value;}
static bool putUCharChecked(Preferences& p,const char* key,uint8_t value){if(p.getUChar(key,(uint8_t)(value^0xFF))==value)return true;return p.putUChar(key,value)>0&&p.getUChar(key,(uint8_t)(value^0xFF))==value;}
static bool putBoolChecked(Preferences& p,const char* key,bool value){if(p.getBool(key,!value)==value)return true;return p.putBool(key,value)>0&&p.getBool(key,!value)==value;}
static bool putU64Checked(Preferences& p,const char* key,uint64_t value){if(p.getULong64(key,~value)==value)return true;return p.putULong64(key,value)>0&&p.getULong64(key,~value)==value;}

static void enforceFixedOldControllers(AppSettings& s){
  if(newLighting())return;
  s.bleAddress=lightingAddress(0);s.bleName=lightingControllerName(0);s.bleProtocol=4;
  s.bleAddress2=lightingAddress(1);s.bleName2=lightingControllerName(1);s.bleProtocol2=4;
}

void SettingsStore::begin(){
  prefs.begin("anderson",false);Preferences wifi;wifi.begin("anderson",true);s.ssid=wifi.getString("ssid","Anderson");s.password=wifi.getString("pass","HarleyD5");wifi.end();s.tz=prefs.getString("tz","EST5EDT,M3.2.0,M11.1.0");
  s.onMinutes=prefs.getUShort("on",17*60);s.offMinutes=prefs.getUShort("off",23*60);s.leadDays=prefs.getUChar("lead",2);s.trailDays=prefs.getUChar("trail",0);s.overlap=prefs.getUChar("overlap",0);
  s.schedulerEnabled=prefs.getBool("sched",true);s.schedule2Enabled=prefs.getBool("sched2",true);s.schedule1StartAtDusk=prefs.getBool("s1dusk",false);s.schedule2EndMinutes=prefs.getUShort("s2end",6*60);s.schedule2EndAtDawn=prefs.getBool("s2dawn",true);s.schedule2Brightness=prefs.getUChar("s2bright",10);if(s.schedule2EndMinutes>=1440)s.schedule2EndMinutes=6*60;if(s.schedule2Brightness<1||s.schedule2Brightness>100)s.schedule2Brightness=10;s.enabledMask=prefs.getULong64("enabled",UINT64_MAX);s.favoriteMask=prefs.getULong64("favorite",(1ULL<<26)|(1ULL<<27)|(1ULL<<29));
  s.bleAddress=prefs.getString("bleaddr",newLighting()?lightingAddress(0):"");s.bleProtocol=prefs.getUChar("bleproto",0);s.bleAddress2=prefs.getString("bleaddr2",newLighting()?lightingAddress(1):"");s.bleProtocol2=prefs.getUChar("bleproto2",0);s.bleName=prefs.getString("blename",newLighting()?lightingControllerName(0):"");s.bleName2=prefs.getString("blename2",newLighting()?lightingControllerName(1):"");s.pixelCount=prefs.getUShort("pixels",100);
  enforceFixedOldControllers(s);
  JsonDocument wled;
  if(!deserializeJson(wled,prefs.getString("wledcfg","{}"))&&(wled["schema"]|0)==1){
    String a=wled["host1"]|String(""),b=wled["host2"]|String("");
    if(!a.length()||validWledHost(a.c_str())){s.wledHost=a;s.wledEnabled=(wled["enabled1"]|false)&&a.length();}
    if(!b.length()||validWledHost(b.c_str())){s.wledHost2=b;s.wledEnabled2=(wled["enabled2"]|false)&&b.length();}
    if(s.wledEnabled&&s.wledEnabled2&&a.equalsIgnoreCase(b))s.wledEnabled2=false;
  }
}
bool SettingsStore::writeSettings(const AppSettings& v){return putStringChecked(prefs,"tz",v.tz)&&putUShortChecked(prefs,"on",v.onMinutes)&&putUShortChecked(prefs,"off",v.offMinutes)&&putUCharChecked(prefs,"lead",v.leadDays)&&putUCharChecked(prefs,"trail",v.trailDays)&&putUCharChecked(prefs,"overlap",v.overlap)&&putBoolChecked(prefs,"sched",v.schedulerEnabled)&&putBoolChecked(prefs,"sched2",v.schedule2Enabled)&&putBoolChecked(prefs,"s1dusk",v.schedule1StartAtDusk)&&putUShortChecked(prefs,"s2end",v.schedule2EndMinutes)&&putBoolChecked(prefs,"s2dawn",v.schedule2EndAtDawn)&&putUCharChecked(prefs,"s2bright",v.schedule2Brightness);}
bool SettingsStore::saveSettings(const AppSettings& next){AppSettings previous=s;if(!writeSettings(next)){writeSettings(previous);return false;}s=next;return true;}
bool SettingsStore::saveBle(){enforceFixedOldControllers(s);return putStringChecked(prefs,"bleaddr",s.bleAddress)&&putUCharChecked(prefs,"bleproto",s.bleProtocol)&&putStringChecked(prefs,"bleaddr2",s.bleAddress2)&&putUCharChecked(prefs,"bleproto2",s.bleProtocol2)&&putStringChecked(prefs,"blename",s.bleName)&&putStringChecked(prefs,"blename2",s.bleName2)&&putUShortChecked(prefs,"pixels",s.pixelCount);}
bool SettingsStore::saveWled(const AppSettings& next){
  if((next.wledHost.length()&&!validWledHost(next.wledHost.c_str()))||(next.wledHost2.length()&&!validWledHost(next.wledHost2.c_str())))return false;
  if((next.wledEnabled&&!next.wledHost.length())||(next.wledEnabled2&&!next.wledHost2.length()))return false;
  if(next.wledEnabled&&next.wledEnabled2&&next.wledHost.equalsIgnoreCase(next.wledHost2))return false;
  JsonDocument d;d["schema"]=1;d["host1"]=next.wledHost;d["enabled1"]=next.wledEnabled;d["host2"]=next.wledHost2;d["enabled2"]=next.wledEnabled2;
  String raw;serializeJson(d,raw);
  // One NVS value commits both transports atomically; BLE keys are never touched.
  if(!putStringChecked(prefs,"wledcfg",raw))return false;
  s.wledHost=next.wledHost;s.wledHost2=next.wledHost2;s.wledEnabled=next.wledEnabled;s.wledEnabled2=next.wledEnabled2;return true;
}
bool SettingsStore::saveAll(){return writeSettings(s)&&putU64Checked(prefs,"enabled",s.enabledMask)&&putU64Checked(prefs,"favorite",s.favoriteMask)&&saveBle()&&saveWled(s);}
bool SettingsStore::saveWiFi(const String& ssid,const String& pass){Preferences wifi;if(!wifi.begin("anderson",false))return false;String oldSsid=s.ssid,oldPass=s.password;if(!putStringChecked(wifi,"ssid",ssid)||!putStringChecked(wifi,"pass",pass)){putStringChecked(wifi,"ssid",oldSsid);putStringChecked(wifi,"pass",oldPass);wifi.end();return false;}wifi.end();s.ssid=ssid;s.password=pass;return true;}
bool SettingsStore::clearWiFi(){return saveWiFi("","");}
