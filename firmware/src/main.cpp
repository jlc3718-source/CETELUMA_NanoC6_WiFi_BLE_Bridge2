#include <Arduino.h>
#include <WiFi.h>
#include <NimBLEDevice.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <FS.h>
#include <SPIFFS.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <esp_app_desc.h>
#include <esp_random.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <nvs_flash.h>
#include <psa/crypto.h>
#include <time.h>
#include <atomic>
#include "WebUIGzip.h"
#include "Types.h"
#include "LightingProfile.h"
#include "NewLightingCatalog.h"
static Effect profileEffectFromString(const String& s){return newLighting()?nativeEffectFromString(s):effectFromString(s);}
static int profileMaxSpeed(int oldMax=5){return newLighting()?8:oldMax;}
static uint8_t profileEventSpeed(size_t i);
#include "EventCatalog.h"
#include "EventColorThemes.h"
#include "EventCategories.h"
#include "EventState.h"
#include "SettingsStore.h"
#include "BleController.h"
#include "Scheduler.h"
#include "PaletteMigration.h"
#include "ColorCorrection.h"
#include "RemoteUpdate.h"
#include "BuildIdentity.h"
#include "LoopWatchdog.h"
#include "AndersonDiagnostics.h"

static constexpr int BLUE_LED=7;
static constexpr int USER_BUTTON=9;

WebServer server(80);
SettingsStore store;
BleController ble;
Scheduler scheduler(&store.get());

bool manualOverride=false,power=true;
static time_t manualOverrideUntil=0;
static bool favoriteOverride=false;
uint8_t brightness=100,speedLevel=1;
Theme runningTheme;
static Theme lastVisibleTheme;
static bool hasLastVisibleTheme=false;
static bool themeHasVisibleColor(const Theme& t){
  if(t.name=="Off")return false;
  for(uint8_t i=0;i<t.colorCount&&i<8;i++)if((t.colors[i]&0xFFFFFFUL)!=0UL)return true;
  return false;
}
static Theme restoredManualTheme(){
  if(hasLastVisibleTheme&&themeHasVisibleColor(lastVisibleTheme))return lastVisibleTheme;
  Theme t;t.name="Yellow";t.effect=Effect::Solid;t.colors[0]=0xE08700;t.colorCount=1;return t;
}
static bool tonightOptionOverride=false;
static time_t tonightOptionUntil=0;
static String tonightOptionId;
uint32_t buttonDown=0;
static time_t lastScheduleMinute=-1;
static uint32_t lastScheduleMinuteProbe=0;
static uint64_t cpuWindowStartUs=0,cpuBusyUs=0;
static uint8_t cpuLoadPct=0;
bool setupAP=false,wifiWasConnected=false;
static bool networkServerStarted=false,loopWatchdogActive=false;
static uint32_t lastStationIp=0,networkServiceRestarts=0;
static std::atomic<bool> networkServiceRefreshPending{false};
static std::atomic<uint32_t> wifiDisconnectCount{0},wifiLastDisconnectReason{0};
static uint32_t lastWiFiRetry=0,wifiOfflineSince=0;
static bool wifiOfflineTimerStarted=false;
static constexpr uint32_t WIFI_RETRY_INTERVAL_MS=30UL*1000UL;
static constexpr uint32_t WIFI_OFFLINE_REBOOT_MS=10UL*60UL*1000UL;
static constexpr uint16_t MAINTENANCE_REBOOT_MINUTES[]={0U,6U*60U,12U*60U,18U*60U};
static constexpr uint8_t MAINTENANCE_REBOOT_COUNT=sizeof(MAINTENANCE_REBOOT_MINUTES)/sizeof(MAINTENANCE_REBOOT_MINUTES[0]);
static bool maintenanceRebootClockInitialized=false;
static int32_t maintenanceRebootHandledSlot=-1;
bool otaUploadAllowed=false,otaUploadOk=false,otaRecoveryRequest=false,otaExternalClaimed=false;int otaUploadResponseCode=403;String otaUploadError;
bool otaAutoRebootPending=false;uint32_t otaAutoRebootAt=0;
static bool firmwareOperationBusy(){return otaExternalClaimed||otaAutoRebootPending||Update.isRunning()||remoteUpdateOperationBusy();}

static uint8_t wifiTxIndex=7; // 19.5 dBm; retain the prior maximum-power default.
static int8_t bleTxDbm=3; // The existing Anderson BLE default was +3 dBm.
static bool bleTxReady=false;
static constexpr wifi_power_t WIFI_TX_VALUES[]={
  WIFI_POWER_8_5dBm,WIFI_POWER_11dBm,WIFI_POWER_13dBm,WIFI_POWER_15dBm,
  WIFI_POWER_17dBm,WIFI_POWER_18_5dBm,WIFI_POWER_19dBm,WIFI_POWER_19_5dBm};
static constexpr int8_t BLE_TX_VALUES[]={-12,-9,-6,-3,0,3,6,9,12,15,18};
static bool supportedBleTx(int v){for(int8_t level:BLE_TX_VALUES)if(level==v)return true;return false;}
static void loadRadioTxSettings(){
  LightingPreferences p;if(!p.begin("anderson-tx",true))return;
  uint8_t savedWifi=p.getUChar("wifi",7);int8_t savedBle=p.getChar("ble",3);p.end();
  if(savedWifi<sizeof(WIFI_TX_VALUES)/sizeof(WIFI_TX_VALUES[0]))wifiTxIndex=savedWifi;
  if(supportedBleTx(savedBle))bleTxDbm=savedBle;
}
static String radioTxJson(){
  JsonDocument d;d["wifiIndex"]=wifiTxIndex;d["wifiDbm"]=(float)((int)WIFI_TX_VALUES[wifiTxIndex])/4.0f;
  d["bleDbm"]=bleTxDbm;d["wifiActualDbm"]=(float)((int)WiFi.getTxPower())/4.0f;
#ifndef MOCK_BLE
  if(bleTxReady){int current=NimBLEDevice::getPower();if(current!=0xFF)d["bleActualDbm"]=current;}
#endif
  d["ok"]=true;String out;serializeJson(d,out);return out;
}


static String colorHex(uint32_t c){char b[8];snprintf(b,sizeof(b),"#%06lX",(unsigned long)c);return b;}
static uint16_t parseTime(const String& s,uint16_t def){if(s.length()<5)return def;int h=s.substring(0,2).toInt(),m=s.substring(3,5).toInt();if(h<0||h>23||m<0||m>59)return def;return h*60+m;}
static String fmtTime(uint16_t m){char b[6];snprintf(b,sizeof(b),"%02d:%02d",m/60,m%60);return b;}
static String fmtDisplayTime(uint16_t m){uint8_t h=(uint8_t)((m/60U)%24U),min=(uint8_t)(m%60U);const bool pm=h>=12U;uint8_t h12=(uint8_t)(h%12U);if(!h12)h12=12U;char b[12];snprintf(b,sizeof(b),"%u:%02u %s",h12,min,pm?"PM":"AM");return String(b);}
static bool timeValid(){return time(nullptr)>1700000000;}
static constexpr const char* ANDERSON_FIRMWARE_VERSION="3.1.114";
static bool bootFirmwareCheckPending=true,bootRecoveryMode=false,bootMarkedHealthy=false;
static uint32_t bootHealthyAfter=0;
static constexpr uint32_t BOOT_HEALTHY_GRACE_MS=120UL*1000UL;
static bool clearBootRecoveryAttempts(){LightingPreferences p;if(!p.begin("anderson-boot",false))return false;const bool ok=(p.getUChar("attempts",255)==0||p.putUChar("attempts",0)>0)&&p.getUChar("attempts",255)==0;p.end();return ok;}
static void noteBootAttempt(){
  LightingPreferences p;if(!p.begin("anderson-boot",false))return;
  uint8_t attempts=p.getString("version","")==ANDERSON_FIRMWARE_VERSION?p.getUChar("attempts",0):0;
  if(attempts<255)++attempts;
  p.putUChar("attempts",attempts);p.putString("version",ANDERSON_FIRMWARE_VERSION);p.end();
  bootRecoveryMode=attempts>=3;
}
static void markBootHealthy(){
  if(bootRecoveryMode||bootMarkedHealthy||(int32_t)(millis()-bootHealthyAfter)<0)return;
  bootHealthyAfter=millis()+30000UL;
  LightingPreferences p;if(!p.begin("anderson-boot",false))return;
  bootMarkedHealthy=p.putUChar("attempts",0)>0;p.end();
}
static bool customScheduleRefreshPending=false;
static uint32_t customScheduleRefreshAt=0;

// ANDERSON_FOUR_DIGIT_PIN_AUTH: PIN hashes live in NVS; browser sessions live only in RAM.
static constexpr uint8_t ROLE_NONE=0,ROLE_USER=1,ROLE_ADMIN=2;
static constexpr const char* AUTH_HEADER="X-Anderson-Session";
static constexpr const char* RECOVERY_PIN_HEADER="X-Anderson-Recovery-PIN";
static constexpr uint32_t AUTH_SESSION_TTL_MS=8UL*60UL*60UL*1000UL;
struct AuthSession{String token;String profile;uint8_t role=ROLE_NONE;uint32_t lastSeen=0;};
static AuthSession authSessions[4];
static bool pinProtectionEnabled=false;
static String shirleyPinSalt,shirleyPinHash,jasonPinSalt,jasonPinHash;
struct PinAttemptState{IPAddress ip;bool used=false;uint8_t failures=0;uint32_t blockedUntil=0;uint32_t lastSeen=0;};
static PinAttemptState pinAttempts[6];

static bool fourDigitPin(const String& pin){if(pin.length()!=4)return false;for(size_t i=0;i<4;i++)if(pin[i]<'0'||pin[i]>'9')return false;return true;}
static String hexBytes(const uint8_t* data,size_t len){static const char h[]="0123456789abcdef";String out;out.reserve(len*2);for(size_t i=0;i<len;i++){out+=h[data[i]>>4];out+=h[data[i]&15];}return out;}
static String randomHex(size_t bytes){uint8_t data[32];if(bytes>sizeof(data))bytes=sizeof(data);esp_fill_random(data,bytes);return hexBytes(data,bytes);}
static String pinDigest(const String& profile,const String& pin,const String& salt){
  String material=String("anderson-pin-v1|")+profile+"|"+salt+"|"+pin;
  if(psa_crypto_init()!=PSA_SUCCESS)return "";
  uint8_t digest[32];size_t digestLen=0;
  if(psa_hash_compute(PSA_ALG_SHA_256,(const uint8_t*)material.c_str(),material.length(),digest,sizeof(digest),&digestLen)!=PSA_SUCCESS||digestLen!=sizeof(digest))return "";
  return hexBytes(digest,sizeof(digest));
}
static bool constantTimeEqual(const String& a,const String& b){if(a.length()!=b.length())return false;uint8_t diff=0;for(size_t i=0;i<a.length();i++)diff|=(uint8_t)(a[i]^b[i]);return diff==0;}
static bool pinRecordConfigured(const String& salt,const String& hash){return salt.length()==32&&hash.length()==64;}
// Exactly two supported profiles: retained salted PINs must remain valid.
static bool allPinAuthConfigured(){return pinRecordConfigured(shirleyPinSalt,shirleyPinHash)&&pinRecordConfigured(jasonPinSalt,jasonPinHash);}
static uint8_t profileRole(const String& profile){return profile=="jason"?ROLE_ADMIN:(profile=="shirley"?ROLE_USER:ROLE_NONE);}
static const char* profileDisplayName(const String& profile){if(profile=="shirley")return "Shirley";if(profile=="jason")return "Jason";return "";}
static void clearAuthSessions(){for(auto&s:authSessions){s.token="";s.profile="";s.role=ROLE_NONE;s.lastSeen=0;}}
static void revokeProfileSessions(const String& profile){for(auto&s:authSessions)if(s.profile==profile){s.token="";s.profile="";s.role=ROLE_NONE;s.lastSeen=0;}}
static bool storePinAuthConfig(bool enabled,const String& ss,const String& sh,const String& js,const String& jh){
  JsonDocument d;d["version"]=5;d["enabled"]=enabled;d["shirleySalt"]=ss;d["shirleyHash"]=sh;d["jasonSalt"]=js;d["jasonHash"]=jh;
  String raw;serializeJson(d,raw);LightingPreferences p;if(!p.begin("anderson-auth",false))return false;size_t wrote=p.putString("config",raw);
  String verify=p.getString("config","");p.end();return wrote==raw.length()&&verify==raw;
}
static void loadPinAuthConfig(){
  LightingPreferences p;if(!p.begin("anderson-auth",true))return;String raw=p.getString("config","");p.end();JsonDocument d;
  if(!raw.length()||deserializeJson(d,raw))return;int schema=d["version"]|0;
  shirleyPinSalt=d["shirleySalt"]|String("");shirleyPinHash=d["shirleyHash"]|String("");
  jasonPinSalt=d["jasonSalt"]|String("");jasonPinHash=d["jasonHash"]|String("");
  pinProtectionEnabled=(d["enabled"]|false)&&allPinAuthConfigured();
  // Device storage migrates to the two-user schema without modifying either retained PIN.
  if(schema<5)storePinAuthConfig(pinProtectionEnabled,shirleyPinSalt,shirleyPinHash,jasonPinSalt,jasonPinHash);
}
static bool configureProfilePins(const String& shirleyPin,const String& jasonPin){
  if(!fourDigitPin(shirleyPin)||!fourDigitPin(jasonPin)||shirleyPin==jasonPin)return false;
  String ss=randomHex(16),js=randomHex(16),sh=pinDigest("shirley",shirleyPin,ss),jh=pinDigest("jason",jasonPin,js);
  if(sh.length()!=64||jh.length()!=64||!storePinAuthConfig(true,ss,sh,js,jh))return false;
  shirleyPinSalt=ss;shirleyPinHash=sh;jasonPinSalt=js;jasonPinHash=jh;pinProtectionEnabled=true;clearAuthSessions();return true;
}
static bool disablePinProtection(){
  if(!allPinAuthConfigured()||!storePinAuthConfig(false,shirleyPinSalt,shirleyPinHash,jasonPinSalt,jasonPinHash))return false;
  pinProtectionEnabled=false;clearAuthSessions();return true;
}
static uint8_t sessionRoleForToken(const String& token,bool touch=true){if(token.length()!=64)return ROLE_NONE;uint32_t now=millis();for(auto&s:authSessions){if(!s.token.length())continue;if((uint32_t)(now-s.lastSeen)>AUTH_SESSION_TTL_MS){s.token="";s.profile="";s.role=ROLE_NONE;continue;}if(constantTimeEqual(s.token,token)){if(touch)s.lastSeen=now;return s.role;}}return ROLE_NONE;}
static String issueAuthSession(uint8_t role,const String& profile){uint32_t now=millis();size_t slot=0;uint32_t oldestAge=0;for(size_t i=0;i<4;i++){uint32_t age=(uint32_t)(now-authSessions[i].lastSeen);if(!authSessions[i].token.length()||age>AUTH_SESSION_TTL_MS){slot=i;break;}if(i==0||age>oldestAge){oldestAge=age;slot=i;}}authSessions[slot].token=randomHex(32);authSessions[slot].profile=profile;authSessions[slot].role=role;authSessions[slot].lastSeen=now;return authSessions[slot].token;}
static String sessionProfileForToken(const String& token){if(token.length()!=64)return "";for(auto&s:authSessions)if(s.token.length()&&constantTimeEqual(s.token,token))return s.profile;return "";}
static void revokeAuthSession(const String& token){for(auto&s:authSessions)if(token.length()&&constantTimeEqual(s.token,token)){s.token="";s.profile="";s.role=ROLE_NONE;s.lastSeen=0;}}
static uint8_t requestRole(){if(!pinProtectionEnabled)return ROLE_ADMIN;return sessionRoleForToken(server.header(AUTH_HEADER));}
static bool bootAllowsControls(){if(!bootFirmwareCheckPending&&!bootRecoveryMode)return true;server.sendHeader("Cache-Control","no-store");server.send(503,"application/json","{\"ok\":false,\"error\":\"Controller is checking firmware or in recovery mode\"}");return false;}
static bool requireRole(uint8_t needed){if(!bootAllowsControls())return false;const String ownerHeader=server.header("X-Anderson-Lighting");if(server.method()==HTTP_POST&&server.uri()!="/api/lighting-system"&&((newLighting()&&ownerHeader!="new")||(ownerHeader.length()&&ownerHeader!=(newLighting()?"new":"old")))){server.send(409,"text/plain","Lighting system changed; reload before controlling lights");return false;}uint8_t role=requestRole();if(role>=needed)return true;server.sendHeader("Cache-Control","no-store");if(role==ROLE_NONE)server.send(401,"application/json","{\"ok\":false,\"error\":\"A valid profile PIN is required\"}");else server.send(403,"application/json","{\"ok\":false,\"error\":\"This profile cannot use that control\"}");return false;}
static bool requireUser(){return requireRole(ROLE_USER);}
static bool requireAdmin(){return requireRole(ROLE_ADMIN);}
static PinAttemptState& currentPinAttempt(){IPAddress ip=server.client().remoteIP();uint32_t now=millis();size_t slot=0;uint32_t oldestAge=0;for(size_t i=0;i<6;i++){if(pinAttempts[i].used&&pinAttempts[i].ip==ip){pinAttempts[i].lastSeen=now;return pinAttempts[i];}if(!pinAttempts[i].used){slot=i;oldestAge=UINT32_MAX;break;}uint32_t age=(uint32_t)(now-pinAttempts[i].lastSeen);if(i==0||age>oldestAge){oldestAge=age;slot=i;}}PinAttemptState& a=pinAttempts[slot];a=PinAttemptState();a.used=true;a.ip=ip;a.lastSeen=now;return a;}
static uint32_t pinRetryAfter(){auto&a=currentPinAttempt();int32_t remaining=(int32_t)(a.blockedUntil-millis());return remaining>0?(uint32_t)(remaining+999)/1000:0;}
static void notePinFailure(){auto&a=currentPinAttempt();if(++a.failures>=5){a.failures=0;a.blockedUntil=millis()+60000UL;}}
static void clearPinFailures(){auto&a=currentPinAttempt();a.failures=0;a.blockedUntil=0;}
static bool verifyProfilePin(const String& profile,const String& pin,uint8_t& role){
  role=profileRole(profile);if(role==ROLE_NONE||!fourDigitPin(pin))return false;
  const String& salt=profile=="jason"?jasonPinSalt:shirleyPinSalt;
  const String& expected=profile=="jason"?jasonPinHash:shirleyPinHash;
  return pinRecordConfigured(salt,expected)&&constantTimeEqual(pinDigest(profile,pin,salt),expected);
}
static bool pinMatchesExistingProfile(const String& profile,const String& pin){
  if(profile!="shirley"&&pinRecordConfigured(shirleyPinSalt,shirleyPinHash)&&constantTimeEqual(pinDigest("shirley",pin,shirleyPinSalt),shirleyPinHash))return true;
  if(profile!="jason"&&pinRecordConfigured(jasonPinSalt,jasonPinHash)&&constantTimeEqual(pinDigest("jason",pin,jasonPinSalt),jasonPinHash))return true;
  return false;
}
static bool updateSingleProfilePin(const String& profile,const String& pin){
  if(!allPinAuthConfigured()||!fourDigitPin(pin)||profileRole(profile)==ROLE_NONE||pinMatchesExistingProfile(profile,pin))return false;
  String salt=randomHex(16),hash=pinDigest(profile,pin,salt);if(hash.length()!=64)return false;
  String ss=shirleyPinSalt,sh=shirleyPinHash,js=jasonPinSalt,jh=jasonPinHash;
  if(profile=="shirley"){ss=salt;sh=hash;}else{js=salt;jh=hash;}
  if(!storePinAuthConfig(pinProtectionEnabled,ss,sh,js,jh))return false;
  shirleyPinSalt=ss;shirleyPinHash=sh;jasonPinSalt=js;jasonPinHash=jh;revokeProfileSessions(profile);return true;
}
static String pinAuthStatusJson(){
  JsonDocument d;String token=server.header(AUTH_HEADER);uint8_t role=pinProtectionEnabled?sessionRoleForToken(token,false):ROLE_NONE;
  String profile=role!=ROLE_NONE?sessionProfileForToken(token):String("");
  d["pinEnabled"]=pinProtectionEnabled;d["configured"]=allPinAuthConfigured();d["pinLength"]=4;d["authenticated"]=role!=ROLE_NONE;
  if(role!=ROLE_NONE){d["role"]=role==ROLE_ADMIN?"admin":"user";d["name"]=profileDisplayName(profile);}
  String out;serializeJson(d,out);return out;
}

// Custom lights and schedules use NVS directly so APP-only OTA updates never touch them.
static bool customFsReady=true;
static bool customStoreLocation(const char* path,const char*& ns,const char*& key){if(!strcmp(path,"/custom_lights.json")){ns="anderson-preset";key="custom";return true;}if(!strcmp(path,"/custom_schedules.json")){ns="anderson-csched";key="items";return true;}return false;}
static String customFileRead(const char* path){const char* ns=nullptr;const char* key=nullptr;if(!customStoreLocation(path,ns,key))return "[]";LightingPreferences p;if(!p.begin(ns,true))return "[]";String r=p.getString(key,"[]");p.end();r.trim();return r.length()?r:"[]";}
static bool customFileWrite(const char* path,const String& data){const char* ns=nullptr;const char* key=nullptr;if(!customStoreLocation(path,ns,key))return false;LightingPreferences p;if(!p.begin(ns,false))return false;size_t wrote=p.putString(key,data);String verify=p.getString(key,"");p.end();return wrote==data.length()&&verify==data;}
static String presetStoreRaw(){return customFileRead("/custom_lights.json");}
static String scheduleStoreRaw(){return customFileRead("/custom_schedules.json");}
static uint32_t nextStoredId(JsonArray arr,const char prefix){uint32_t maxId=0;for(JsonObject o:arr){String id=o["id"].as<String>();if(id.length()>1&&id[0]==prefix){uint32_t n=id.substring(1).toInt();if(n>maxId)maxId=n;}}LightingPreferences p;if(!p.begin("anderson-ids",false))return 0;const char* key=prefix=='p'?"preset":"sched";uint32_t stored=p.getUInt(key,0),next=max(maxId,stored)+1;size_t wrote=p.putUInt(key,next);bool ok=wrote>0&&p.getUInt(key,0)==next;p.end();return ok?next:0;}
static bool jsonArrayValid(const String& raw){JsonDocument d;return !deserializeJson(d,raw)&&d.is<JsonArray>();}
static void migrateLegacyCustomStorage(){String lights=presetStoreRaw();if(!jsonArrayValid(lights))customFileWrite("/custom_lights.json","[]");String schedules=scheduleStoreRaw();if(!jsonArrayValid(schedules))customFileWrite("/custom_schedules.json","[]");}

// Complete the legacy calendar marker without resetting user data.
// The compiled catalog, eventStateBegin(), and seedMasterSceneFavoritesV4() provide defaults.
static bool writeMasterFavoriteColors(){JsonDocument d;JsonArray a=d.to<JsonArray>();for(size_t i=0;i<ANDERSON_COLOR_PALETTE_COUNT;i++)a.add(colorHex(newLighting()?newLightingPalette(i):ANDERSON_COLOR_PALETTE[i].output));String raw;serializeJson(d,raw);LightingPreferences p;if(!p.begin("anderson-colors",false))return false;size_t wrote=p.putString("saved",raw);bool ok=wrote==raw.length()&&p.getString("saved","")==raw;p.end();return ok;}
static bool migrateMasterCalendarV1(){
  LightingPreferences marker;if(!marker.begin("anderson",true))return false;uint8_t rev=marker.getUChar("calendarrev",0);marker.end();if(rev>=1)return true;
  // eventStateBegin() initializes the corrected event-state store before this call.
  // A failed legacy migration must not erase subsequent event edits or custom favorites.
  if(!writeMasterFavoriteColors())return false;
  if(!marker.begin("anderson",false))return false;marker.putUChar("calendarrev",1);bool ok=marker.getUChar("calendarrev",0)==1;marker.end();return ok;
}

struct MasterSceneFavorite{const char* id;const char* label;};
static constexpr MasterSceneFavorite MASTER_SCENE_FAVORITES[]={
  {"evt006","New Year's Day"},
  {"evt011","Martin Luther King Jr. Day"},
  {"evt026","Presidents' Day"},
  {"evt025","Valentine's Day"},
  {"evt027","Mardi Gras"},
  {"evt046","St. Patrick's Day"},
  {"evt061","April Fools' Day"},
  {"evt065","Easter"},
  {"evt087","Mother's Day"},
  {"evt095","Memorial Day"},
  {"evt105","Flag Day"},
  {"evt109","Father's Day"},
  {"evt106","Juneteenth"},
  {"evt118","Independence Day"},
  {"evt144","Labor Day"},
  {"evt135","Childhood Cancer Awareness Month"},
  {"evt134","Suicide Prevention Awareness Month"},
  {"evt145","988 Day"},
  {"evt146","World Suicide Prevention Day"},
  {"evt147","Patriot Day / 9-11 Remembrance"},
  {"evt173","Indigenous Peoples' / Columbus Day"},
  {"evt179","Halloween"},
  {"evt193","Veterans Day"},
  {"evt197","Thanksgiving"},
  {"evt202","Hanukkah"},
  {"evt208","Christmas Day"},
  {"evt209","Kwanzaa"},
  {"evt210","New Year's Eve"},
};
static constexpr size_t MASTER_SCENE_FAVORITE_COUNT=sizeof(MASTER_SCENE_FAVORITES)/sizeof(MASTER_SCENE_FAVORITES[0]);
static_assert(MASTER_SCENE_FAVORITE_COUNT==28,"Scene Favorites must match the approved 28-scene list");

static bool seedMasterSceneFavoritesV4(){
  LightingPreferences marker;if(!marker.begin("anderson",true))return false;uint8_t rev=marker.getUChar("calendarrev",0);marker.end();if(rev>=4)return true;
  size_t indices[MASTER_SCENE_FAVORITE_COUNT];
  for(size_t n=0;n<MASTER_SCENE_FAVORITE_COUNT;n++){int idx=eventIndexById(MASTER_SCENE_FAVORITES[n].id);if(idx<0||idx>=(int)MAX_BUILTIN_EVENTS)return false;indices[n]=(size_t)idx;}
  if(!eventStateReplaceFavorites(indices,MASTER_SCENE_FAVORITE_COUNT))return false;
  auto& settings=store.get();settings.favoriteMask=0;if(!store.saveAll())return false;
  if(!marker.begin("anderson",false))return false;marker.putUChar("calendarrev",4);bool ok=marker.getUChar("calendarrev",0)==4;marker.end();return ok;
}

static bool storageReadOnlyHealthCheck(){
  LightingPreferences p;if(!p.begin("anderson",true))return false;(void)p.getString("tz","");p.end();
  return jsonArrayValid(presetStoreRaw())&&jsonArrayValid(scheduleStoreRaw());
}
static bool storageWriteSelfTest(){LightingPreferences p;if(!p.begin("anderson-test",false))return false;const String t="ANDERSON_STORAGE_OK";size_t n=p.putString("rw",t);String r=p.getString("rw","");p.remove("rw");p.end();return n==t.length()&&r==t;}
static bool storageHealthCheck(){
  const bool readOk=storageReadOnlyHealthCheck();String lastTested;LightingPreferences marker;
  if(marker.begin("anderson",true)){lastTested=marker.getString("storver","");marker.end();}
  if(readOk&&lastTested==ANDERSON_FIRMWARE_VERSION)return true;
  if(!storageWriteSelfTest())return false;
  if(!marker.begin("anderson",false))return false;const String version=ANDERSON_FIRMWARE_VERSION;size_t wrote=marker.putString("storver",version);String verify=marker.getString("storver","");marker.end();
  return wrote==version.length()&&verify==version;
}

static bool loadPresetThemeFromArray(JsonArray presets,const String& id,Theme& t,uint8_t& br,uint8_t& sp,String* outName=nullptr,bool activeOnly=false){for(JsonObject o:presets){if(o["id"].as<String>()!=id)continue;if(activeOnly&&!(o["enabled"]|true))return false;t.name=o["name"].as<String>();if(outName)*outName=t.name;t.effect=profileEffectFromString(o["effect"].as<String>());if(newLighting()){t.nativeVariant=constrain(o["variant"]|0,0,255);t.nativeDirection=constrain(o["direction"]|1,1,6);t.nativeDensity=constrain(o["density"]|100,0,100);t.nativeRate=constrain(o["nativeSpeed"]|0,0,100);}t.colorCount=0;for(JsonVariant v:o["colors"].as<JsonArray>()){if(t.colorCount>=8)break;String cs=v.as<String>();if(cs.startsWith("#"))cs.remove(0,1);if(cs.length())t.colors[t.colorCount++]=strtoul(cs.c_str(),nullptr,16);}if(!t.colorCount){t.colors[0]=0xE08700;t.colorCount=1;}br=constrain(o["brightness"]|100,1,100);sp=constrain(o["speed"]|1,1,profileMaxSpeed());return true;}return false;}
static bool loadPresetTheme(const String& id,Theme& t,uint8_t& br,uint8_t& sp,String* outName=nullptr,bool activeOnly=false){JsonDocument list;if(deserializeJson(list,presetStoreRaw())||!list.is<JsonArray>())return false;return loadPresetThemeFromArray(list.as<JsonArray>(),id,t,br,sp,outName,activeOnly);}
static bool resolveCustomSchedule(const tm& l,Theme& t,uint8_t& br,uint8_t& sp,String* scheduleId=nullptr){JsonDocument schedules,presets;if(deserializeJson(schedules,scheduleStoreRaw())||!schedules.is<JsonArray>()||deserializeJson(presets,presetStoreRaw())||!presets.is<JsonArray>())return false;bool found=false;for(JsonObject o:schedules.as<JsonArray>()){if(!(o["enabled"]|true))continue;int m=o["month"]|0,d=o["day"]|0,y=o["year"]|0;bool annual=o["annual"]|true;if(m!=l.tm_mon+1||d!=l.tm_mday||(!annual&&y!=l.tm_year+1900))continue;Theme q;uint8_t qb=100,qs=1;if(loadPresetThemeFromArray(presets.as<JsonArray>(),o["presetId"].as<String>(),q,qb,qs,nullptr,true)){t=q;br=qb;sp=min((uint8_t)profileMaxSpeed(2),qs);if(scheduleId)*scheduleId=o["id"].as<String>();found=true;}}return found;}

static bool otaPartitionValid(const esp_partition_t* p){
  if(!p)return false;esp_app_desc_t desc{};return esp_ota_get_partition_description(p,&desc)==ESP_OK;
}
static const char* resetReasonName(){
  switch(esp_reset_reason()){
    case ESP_RST_POWERON:return "Power on";
    case ESP_RST_SW:return "Software reboot";
    case ESP_RST_TASK_WDT:return "Application watchdog";
    case ESP_RST_INT_WDT:return "Interrupt watchdog";
    case ESP_RST_WDT:return "System watchdog";
    case ESP_RST_PANIC:return "Software exception";
    case ESP_RST_BROWNOUT:return "Low supply voltage";
    case ESP_RST_DEEPSLEEP:return "Deep sleep wake";
    default:return "Other reset";
  }
}
static String firmwareJson(){
  JsonDocument d;const esp_partition_t* running=esp_ota_get_running_partition();const esp_partition_t* next=esp_ota_get_next_update_partition(running);
  d["version"]=ANDERSON_FIRMWARE_VERSION;d["buildCommit"]=ANDERSON_BUILD_COMMIT;d["runningPartition"]=running?running->label:"";d["nextPartition"]=next?next->label:"";d["slotSize"]=next?(uint32_t)next->size:0;d["previousAvailable"]=otaPartitionValid(next);
  d["uptimeMs"]=(uint32_t)millis();d["resetReason"]=resetReasonName();d["loopWatchdog"]=loopWatchdogActive;
  esp_app_desc_t desc{};if(running&&esp_ota_get_partition_description(running,&desc)==ESP_OK){d["appVersion"]=desc.version;d["project"]=desc.project_name;d["buildDate"]=desc.date;d["buildTime"]=desc.time;}
  String out;serializeJson(d,out);return out;
}

static uint8_t maintenanceRebootSlotForMinute(uint16_t minute){
  uint8_t slot=0;for(uint8_t i=1;i<MAINTENANCE_REBOOT_COUNT;i++){if(minute<MAINTENANCE_REBOOT_MINUTES[i])break;slot=i;}return slot;
}
static int32_t maintenanceRebootDayKey(const tm& local){return (int32_t)(local.tm_year+1900)*366+(int32_t)local.tm_yday;}
static String maintenanceRebootLabel(uint16_t minute){
  uint8_t h=(uint8_t)(minute/60U),m=(uint8_t)(minute%60U);const bool pm=h>=12;uint8_t h12=(uint8_t)(h%12U);if(!h12)h12=12;char b[12];snprintf(b,sizeof(b),"%u:%02u %s",h12,m,pm?"PM":"AM");return String(b);
}
static bool nextMaintenanceReboot(time_t now,time_t& nextAt,uint32_t& secondsRemaining,uint16_t& nextMinute){
  tm base{};if(!localtime_r(&now,&base))return false;
  for(uint8_t dayOffset=0;dayOffset<2;dayOffset++)for(uint8_t i=0;i<MAINTENANCE_REBOOT_COUNT;i++){
    tm candidate=base;candidate.tm_mday+=dayOffset;candidate.tm_hour=MAINTENANCE_REBOOT_MINUTES[i]/60U;candidate.tm_min=MAINTENANCE_REBOOT_MINUTES[i]%60U;candidate.tm_sec=0;candidate.tm_isdst=-1;
    time_t when=mktime(&candidate);if(when<now)continue;
    tm normalized{};if(!localtime_r(&when,&normalized))continue;int32_t key=maintenanceRebootDayKey(normalized)*MAINTENANCE_REBOOT_COUNT+i;
    if(maintenanceRebootClockInitialized&&key<=maintenanceRebootHandledSlot)continue;
    nextAt=when;secondsRemaining=when>now?(uint32_t)(when-now):0U;nextMinute=MAINTENANCE_REBOOT_MINUTES[i];return true;
  }
  return false;
}
static String systemJson(){
  JsonDocument d;const bool wifiConnected=WiFi.status()==WL_CONNECTED;const esp_partition_t* running=esp_ota_get_running_partition();const uint32_t slotBytes=running?(uint32_t)running->size:0;const uint32_t appBytes=(uint32_t)ESP.getSketchSize();
  d["version"]=ANDERSON_FIRMWARE_VERSION;d["cpuLoad"]=cpuLoadPct;d["cpuMhz"]=(uint32_t)getCpuFrequencyMhz();d["uptimeMs"]=(uint32_t)millis();
  d["resetReason"]=resetReasonName();d["loopWatchdog"]=loopWatchdogActive;d["wifiDisconnects"]=wifiDisconnectCount.load();d["wifiLastReason"]=wifiLastDisconnectReason.load();d["networkRestarts"]=networkServiceRestarts;
  d["heapTotal"]=(uint32_t)ESP.getHeapSize();d["heapFree"]=(uint32_t)ESP.getFreeHeap();d["heapMin"]=(uint32_t)ESP.getMinFreeHeap();d["heapLargest"]=(uint32_t)ESP.getMaxAllocHeap();
  d["wifiConnected"]=wifiConnected;d["rssi"]=wifiConnected?WiFi.RSSI():0;d["ssid"]=wifiConnected?WiFi.SSID():String("");d["ip"]=wifiConnected?WiFi.localIP().toString():WiFi.softAPIP().toString();
  d["bleConnected"]=ble.connected();d["bleCount"]=ble.connectedCount();d["appBytes"]=appBytes;d["slotBytes"]=slotBytes;d["appFreeBytes"]=slotBytes>appBytes?slotBytes-appBytes:0;
  nvs_stats_t nvsStats{};if(nvs_get_stats(nullptr,&nvsStats)==ESP_OK){d["nvsUsedEntries"]=(uint32_t)nvsStats.used_entries;d["nvsFreeEntries"]=(uint32_t)nvsStats.free_entries;d["nvsTotalEntries"]=(uint32_t)nvsStats.total_entries;}
  d["storageHealth"]=customFsReady?"OK":"Failed";d["storageWriteTestPolicy"]="Firmware upgrade or read failure";
  d["rebootSchedule"]="12:00 AM • 6:00 AM • 12:00 PM • 6:00 PM";
  if(timeValid()){time_t now=time(nullptr),nextAt=0;uint32_t remaining=0;uint16_t nextMinute=0;if(nextMaintenanceReboot(now,nextAt,remaining,nextMinute)){d["nextReboot"]=maintenanceRebootLabel(nextMinute);d["nextRebootEpoch"]=(int64_t)nextAt;d["nextRebootSeconds"]=remaining;}}
  else d["nextReboot"]="Waiting for time sync";
  String out;serializeJson(d,out);return out;
}

// The independent recovery page is compressed separately by tools/release.py.


static EventColorTheme activeEventColorTheme=EventColorTheme::V3029;
static uint32_t eventColorThemeGeneration=1;
static uint8_t profileEventSpeed(size_t i){return newLighting()?newLightingEventSpeed(i):eventSpeed(i);}
static bool loadEventColorTheme(){LightingPreferences p;if(!p.begin("anderson-evpal",true))return false;String id=p.getString("scheme","3.0.29");uint32_t g=p.getUInt("gen",1);p.end();activeEventColorTheme=newLighting()&&id=="major16"?EventColorTheme::MajorExpanded:id=="1"?EventColorTheme::MajorUS:(id=="3.0.28"?EventColorTheme::V3028:EventColorTheme::V3029);eventColorThemeGeneration=max((uint32_t)1,g);return true;}
static bool setEventColorTheme(EventColorTheme next){if(next==activeEventColorTheme)return true;uint32_t nextGen=eventColorThemeGeneration+1;if(!nextGen)nextGen=1;LightingPreferences p;if(!p.begin("anderson-evpal",false))return false;String id=eventColorThemeId(next);size_t ws=p.putString("scheme",id),wg=p.putUInt("gen",nextGen);bool ok=ws==id.length()&&wg>0&&p.getString("scheme","")==id&&p.getUInt("gen",0)==nextGen;p.end();if(!ok)return false;activeEventColorTheme=next;eventColorThemeGeneration=nextGen;return true;}
bool eventAllowedInActiveSchedule(size_t i){
  if(i>=EVENT_COUNT||!eventColorThemeIncludesEvent(activeEventColorTheme,i))return false;
  return activeEventColorTheme==EventColorTheme::MajorUS||activeEventColorTheme==EventColorTheme::MajorExpanded||eventCategoryAllowsEvent(i);
}

struct EventOverrideCfg{
  bool valid=false;Effect effect=Effect::Jump;uint32_t colors[8]={0};uint8_t colorCount=0;uint8_t speed=1;uint8_t paletteOption=0;
  bool scheduleValid=false;uint8_t scheduleMode=0;uint16_t scheduleYear=0;
  uint8_t startMonth=0,startDay=0,endMonth=0,endDay=0;bool customTime=false;uint16_t startMinutes=0,endMinutes=0;
};
static EventOverrideCfg eventOverrides[MAX_BUILTIN_EVENTS];
static uint32_t eventScheduleOverrideGeneration=1;
static String eventOverrideKey(size_t i){return String("e")+String((unsigned)i);}
static int eventDaysInMonth(int year,int month){if(month<1||month>12)return 0;static const uint8_t days[]={31,28,31,30,31,30,31,31,30,31,30,31};if(month!=2)return days[month-1];bool leap=(year%4==0&&year%100!=0)||year%400==0;return leap?29:28;}
static bool eventMonthDayValid(int year,int month,int day){return month>=1&&month<=12&&day>=1&&day<=eventDaysInMonth(year,month);}
static bool eventOverrideDateActive(const EventOverrideCfg&o,const tm& local){
  if(!o.scheduleValid||o.scheduleMode==0)return false;
  const int year=local.tm_year+1900,month=local.tm_mon+1,day=local.tm_mday,md=month*100+day;
  if(o.scheduleMode==3)return (!o.scheduleYear||year==o.scheduleYear)&&month==o.startMonth;
  if(o.scheduleMode==1)return (!o.scheduleYear||year==o.scheduleYear)&&month==o.startMonth&&day==o.startDay;
  if(o.scheduleMode!=2)return false;
  const int startMd=o.startMonth*100+o.startDay,endMd=o.endMonth*100+o.endDay;
  if(!o.scheduleYear)return startMd<=endMd?(md>=startMd&&md<=endMd):(md>=startMd||md<=endMd);
  tm probe=local;probe.tm_hour=12;probe.tm_min=0;probe.tm_sec=0;probe.tm_isdst=-1;time_t current=mktime(&probe);
  tm start{};start.tm_year=o.scheduleYear-1900;start.tm_mon=o.startMonth-1;start.tm_mday=o.startDay;start.tm_hour=12;start.tm_isdst=-1;time_t from=mktime(&start);
  tm finish{};finish.tm_year=o.scheduleYear-1900+(endMd<startMd?1:0);finish.tm_mon=o.endMonth-1;finish.tm_mday=o.endDay;finish.tm_hour=12;finish.tm_isdst=-1;time_t to=mktime(&finish);
  return current>=from&&current<=to;
}
static bool eventOverrideTimeActive(const EventOverrideCfg&o,const tm& local){
  if(!o.scheduleValid||!o.customTime||o.startMinutes==o.endMinutes)return true;int minute=local.tm_hour*60+local.tm_min;
  return o.startMinutes<o.endMinutes?(minute>=o.startMinutes&&minute<o.endMinutes):(minute>=o.startMinutes||minute<o.endMinutes);
}
bool eventEffectiveUsesMonthTier(size_t i){if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return false;const auto&o=eventOverrides[i];if(o.scheduleValid&&o.scheduleMode>0)return o.scheduleMode==3;return EVENTS[i].rule==RuleType::Month;}
bool eventEffectiveDateActiveOn(size_t i,const tm& local){if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return false;const auto&o=eventOverrides[i];return o.scheduleValid&&o.scheduleMode>0?eventOverrideDateActive(o,local):eventActiveOn(i,local);}
bool eventEffectiveActiveOn(size_t i,const tm& local){if(!eventEffectiveDateActiveOn(i,local))return false;return i<MAX_BUILTIN_EVENTS?eventOverrideTimeActive(eventOverrides[i],local):true;}
bool eventEffectiveWindowDateActiveOn(size_t i,const tm& local,uint8_t lead,uint8_t trail){if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return false;const auto&o=eventOverrides[i];if(o.scheduleValid&&o.scheduleMode>0)return false;return eventWindowActiveOn(i,local,lead,trail);}
bool eventEffectiveWindowActiveOn(size_t i,const tm& local,uint8_t lead,uint8_t trail){if(!eventEffectiveWindowDateActiveOn(i,local,lead,trail))return false;return i<MAX_BUILTIN_EVENTS?eventOverrideTimeActive(eventOverrides[i],local):true;}
bool eventEffectiveOccursInMonth(size_t i,int year,int month){
  if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return false;const auto&o=eventOverrides[i];if(!o.scheduleValid||o.scheduleMode==0)return eventOccursInMonth(i,year,month);
  int days=eventDaysInMonth(year,month);for(int day=1;day<=days;day++){tm probe{};probe.tm_year=year-1900;probe.tm_mon=month-1;probe.tm_mday=day;probe.tm_hour=12;probe.tm_isdst=-1;mktime(&probe);if(eventOverrideDateActive(o,probe))return true;}return false;
}
static String eventMonthName(uint8_t month){static const char* names[]={"","January","February","March","April","May","June","July","August","September","October","November","December"};return month<=12?String(names[month]):String("");}
String eventEffectiveWhen(size_t i,int year){
  if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return "No scheduled date";const auto&o=eventOverrides[i];String label;
  if(!o.scheduleValid||o.scheduleMode==0)label=eventWhen(i,year);
  else if(o.scheduleMode==3)label=String("All ")+eventMonthName(o.startMonth)+(o.scheduleYear?String(" ")+String(o.scheduleYear):String(" every year"));
  else if(o.scheduleMode==1)label=eventMonthName(o.startMonth)+" "+String(o.startDay)+(o.scheduleYear?String(", ")+String(o.scheduleYear):String(" every year"));
  else label=eventMonthName(o.startMonth)+" "+String(o.startDay)+" - "+eventMonthName(o.endMonth)+" "+String(o.endDay)+(o.scheduleYear?String(", ")+String(o.scheduleYear):String(" every year"));
  if(o.scheduleValid&&o.customTime)label+=String(" • ")+fmtDisplayTime(o.startMinutes)+" - "+fmtDisplayTime(o.endMinutes);return label;
}
time_t eventEffectiveStartEpoch(size_t i,int year){
  if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return 0;const auto&o=eventOverrides[i];if(!o.scheduleValid||o.scheduleMode==0){time_t base=eventStartEpoch(i,year);if(!base||!o.scheduleValid||!o.customTime)return base;tm local{};localtime_r(&base,&local);local.tm_hour=o.startMinutes/60;local.tm_min=o.startMinutes%60;local.tm_sec=0;local.tm_isdst=-1;return mktime(&local);}
  if(o.scheduleYear&&year!=o.scheduleYear)return 0;tm local{};local.tm_year=year-1900;local.tm_mon=o.startMonth-1;local.tm_mday=o.scheduleMode==3?1:o.startDay;local.tm_hour=o.customTime?o.startMinutes/60:0;local.tm_min=o.customTime?o.startMinutes%60:0;local.tm_sec=0;local.tm_isdst=-1;return mktime(&local);
}
uint32_t eventEffectiveScheduleGeneration(){return eventScheduleOverrideGeneration;}
static void addEventScheduleJson(JsonObject e,size_t i,int year){
  const auto&o=eventOverrides[i];JsonObject sc=e["schedule"].to<JsonObject>();sc["customized"]=o.scheduleValid;
  sc["mode"]=!o.scheduleValid||o.scheduleMode==0?"default":(o.scheduleMode==1?"date":(o.scheduleMode==2?"range":"month"));sc["annual"]=!o.scheduleYear;sc["year"]=o.scheduleYear;
  time_t base=eventStartEpoch(i,year);tm start{};if(base)localtime_r(&base,&start);uint8_t dm=base?(uint8_t)(start.tm_mon+1):1,dd=base?(uint8_t)start.tm_mday:1;
  sc["startMonth"]=o.scheduleValid&&o.scheduleMode>0?o.startMonth:dm;sc["startDay"]=o.scheduleValid&&o.scheduleMode>0?o.startDay:dd;sc["endMonth"]=o.scheduleValid&&o.scheduleMode>0?o.endMonth:dm;sc["endDay"]=o.scheduleValid&&o.scheduleMode>0?o.endDay:dd;
  sc["customTime"]=o.scheduleValid&&o.customTime;sc["start"]=fmtTime(o.startMinutes);sc["end"]=fmtTime(o.endMinutes);sc["builtIn"]=eventWhen(i,year);
}
static uint8_t scheduledEventSpeedHint=1;
static bool applyHolidayOption(size_t index,uint8_t option,Theme& t){if(option==255){Theme original=themeFromEvent(index);applyNewLightingEventDefaults(index,activeEventColorTheme,original);t.colorCount=original.colorCount;for(uint8_t j=0;j<t.colorCount;++j)t.colors[j]=original.colors[j];return true;}for(const auto& choice:NEW_HOLIDAY_OPTIONS)if(choice.event==index&&choice.option==option){t.colorCount=choice.count;for(uint8_t j=0;j<choice.count;++j)t.colors[j]=eventColorPresetValue(choice.slots[j]);return true;}return false;}
static void addHolidayOptions(JsonObject e,size_t index){if(!newLighting())return;JsonArray choices=e["colorOptions"].to<JsonArray>();for(const auto& c:NEW_HOLIDAY_OPTIONS)if(c.event==index){JsonObject row=choices.add<JsonObject>();row["id"]=c.option;row["name"]=c.name;JsonArray colors=row["colors"].to<JsonArray>();for(uint8_t j=0;j<c.count;++j)colors.add(colorHex(eventColorPresetValue(c.slots[j])));}if(choices.size()){Theme t=themeFromEvent(index);applyNewLightingEventDefaults(index,activeEventColorTheme,t);JsonArray a=e["defaultColors"].to<JsonArray>();for(uint8_t j=0;j<t.colorCount;++j)a.add(colorHex(t.colors[j]));e["colorOption"]=eventOverrides[index].paletteOption;}}
Theme applyEventOverrideByIndex(size_t i,const Theme& base){Theme t=base;if(i<EVENT_COUNT){if(newLighting())applyNewLightingEventDefaults(i,activeEventColorTheme,t);else if(activeEventColorTheme==EventColorTheme::MajorUS)applyMajorUsEventColors(i,t);else if(activeEventColorTheme==EventColorTheme::V3028)applyOriginalEventColors(i,t);else applyModernEventColors(t);}scheduledEventSpeedHint=profileEventSpeed(i);if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS||!eventOverrides[i].valid)return t;const auto&o=eventOverrides[i];scheduledEventSpeedHint=constrain(o.speed,1,profileMaxSpeed(2));t.effect=o.effect;if(newLighting()&&o.paletteOption&&applyHolidayOption(i,o.paletteOption,t))return t;if(o.colorCount){t.colorCount=o.colorCount;for(uint8_t c=0;c<t.colorCount;c++)t.colors[c]=o.colors[c];if(!newLighting())applyModernEventColors(t);}return t;}
static Theme effectiveEventTheme(size_t i){return applyEventOverrideByIndex(i,themeFromEvent(i));}

static bool currentLightingNight(tm& night){
  if(!timeValid())return false;
  time_t now=time(nullptr);tm local{};localtime_r(&now,&local);auto& cfg=store.get();
  const bool s1=cfg.schedulerEnabled&&scheduler.inRunWindow(local);
  const bool s2=cfg.schedule2Enabled&&scheduler.inSchedule2Window(local);
  night=local;
  if(s2&&!s1){
    const int mins=local.tm_hour*60+local.tm_min;
    const uint16_t start=cfg.schedule1StartAtDusk?scheduler.civilDuskMinutes(local):cfg.onMinutes;
    if(mins<start)night.tm_mday-=1;
  }
  night.tm_hour=12;night.tm_min=0;night.tm_sec=0;night.tm_isdst=-1;mktime(&night);return true;
}
static bool samePlannedScene(bool aa,const Theme& a,uint8_t abr,uint8_t asp,bool ba,const Theme& b,uint8_t bbr,uint8_t bsp){
  if(aa!=ba)return false;if(!aa)return true;
  if(abr!=bbr||asp!=bsp||a.name!=b.name||a.effect!=b.effect||a.colorCount!=b.colorCount)return false;
  for(uint8_t i=0;i<a.colorCount;i++)if(a.colors[i]!=b.colors[i])return false;return true;
}
static bool plannedScheduleAt(time_t epoch,Theme& theme,uint8_t& br,uint8_t& sp){
  tm local{};localtime_r(&epoch,&local);auto& cfg=store.get();
  const bool s1=cfg.schedulerEnabled&&scheduler.inRunWindow(local);
  const bool s2=cfg.schedule2Enabled&&scheduler.inSchedule2Window(local);
  if(!s1&&!s2)return false;
  tm themeLocal=local;
  if(s2&&!s1){
    const int mins=local.tm_hour*60+local.tm_min;
    const uint16_t start=cfg.schedule1StartAtDusk?scheduler.civilDuskMinutes(local):cfg.onMinutes;
    if(mins<start){themeLocal.tm_mday-=1;themeLocal.tm_isdst=-1;mktime(&themeLocal);}
  }
  br=100;sp=1;
  if(!resolveCustomSchedule(themeLocal,theme,br,sp)){scheduledEventSpeedHint=1;theme=scheduler.resolve(themeLocal);sp=scheduledEventSpeedHint;}
  if(s2&&!s1)br=cfg.schedule2Brightness;
  return true;
}
static time_t nextPlannedScheduleChange(time_t now){
  Theme base;uint8_t baseBr=100,baseSp=1;const bool baseActive=plannedScheduleAt(now,base,baseBr,baseSp);
  time_t probe=((now/60)+1)*60;
  for(uint16_t i=0;i<24U*60U;i++,probe+=60){
    Theme next;uint8_t br=100,sp=1;const bool active=plannedScheduleAt(probe,next,br,sp);
    if(!samePlannedScene(baseActive,base,baseBr,baseSp,active,next,br,sp))return probe;
    if((i&31U)==0U)yield();
  }
  return now+24*60*60;
}
// A favorite replaces the scene, not the configured lighting on/off window.
static bool favoriteSchedulePoweredAt(time_t epoch){
  tm local{};localtime_r(&epoch,&local);const auto& cfg=store.get();
  return (cfg.schedulerEnabled&&scheduler.inRunWindow(local))||
         (cfg.schedule2Enabled&&scheduler.inSchedule2Window(local));
}
static time_t nextFavoritePowerBoundary(time_t now){
  const bool active=favoriteSchedulePoweredAt(now);
  time_t probe=((now/60)+1)*60;
  for(uint16_t i=0;i<24U*60U;i++,probe+=60){
    if(favoriteSchedulePoweredAt(probe)!=active)return probe;
    if((i&31U)==0U)yield();
  }
  return now+24*60*60;
}
static void clearFavoriteOverride(){
  favoriteOverride=false;
  LightingPreferences p;if(p.begin("anderson-favrun",false)){if(p.isKey("active"))p.remove("active");p.end();}
}
static bool saveFavoriteOverride(){
  JsonDocument d;d["until"]=(int64_t)manualOverrideUntil;d["name"]=runningTheme.name;
  d["effect"]=effectName(runningTheme.effect);d["brightness"]=brightness;d["speed"]=speedLevel;
  d["target"]=ble.getTarget();if(newLighting()){d["variant"]=runningTheme.nativeVariant;d["direction"]=runningTheme.nativeDirection;d["density"]=runningTheme.nativeDensity;d["nativeSpeed"]=runningTheme.nativeRate;}JsonArray a=d["colors"].to<JsonArray>();
  for(uint8_t i=0;i<runningTheme.colorCount&&i<8;i++)a.add(runningTheme.colors[i]&0xFFFFFFUL);
  String raw;serializeJson(d,raw);LightingPreferences p;if(!p.begin("anderson-favrun",false))return false;
  const bool ok=p.putString("active",raw)==raw.length();p.end();return ok;
}
static void restoreFavoriteOverride(){
  LightingPreferences p;if(!p.begin("anderson-favrun",true))return;
  String raw=p.getString("active","");p.end();if(!raw.length())return;
  JsonDocument d;if(deserializeJson(d,raw)){clearFavoriteOverride();return;}
  time_t until=(time_t)(d["until"]|int64_t(0));JsonArray a=d["colors"].as<JsonArray>();
  String name=d["name"]|String("");
  if(name.isEmpty()||a.isNull()||a.size()==0||a.size()>8||
     (timeValid()&&until>0&&time(nullptr)>=until)){clearFavoriteOverride();return;}
  Theme restored;restored.name=name;restored.effect=profileEffectFromString(d["effect"]|String("Jump"));if(newLighting()){restored.nativeVariant=constrain(d["variant"]|0,0,255);restored.nativeDirection=constrain(d["direction"]|1,1,6);restored.nativeDensity=constrain(d["density"]|100,0,100);restored.nativeRate=constrain(d["nativeSpeed"]|0,0,100);}restored.colorCount=0;
  for(JsonVariant c:a)restored.colors[restored.colorCount++]=c.as<uint32_t>()&0xFFFFFFUL;
  if(!themeHasVisibleColor(restored)){clearFavoriteOverride();return;}
  runningTheme=restored;brightness=constrain(d["brightness"]|100,1,100);speedLevel=constrain(d["speed"]|1,1,profileMaxSpeed());
  ble.setTarget(constrain(d["target"]|0,0,2));power=true;
  favoriteOverride=true;manualOverride=true;manualOverrideUntil=until;
}
static size_t collectTonightOptions(const tm& night,bool seen[MAX_BUILTIN_EVENTS],Theme* customTheme=nullptr,uint8_t* customBr=nullptr,uint8_t* customSp=nullptr,String* customId=nullptr){
  memset(seen,0,sizeof(bool)*MAX_BUILTIN_EVENTS);
  Theme ct;uint8_t cb=100,cs=1;String cid;
  if(resolveCustomSchedule(night,ct,cb,cs,&cid)){
    if(customTheme)*customTheme=ct;if(customBr)*customBr=cb;if(customSp)*customSp=cs;if(customId)*customId=cid;return 1;
  }
  auto& cfg=store.get();bool eligible[MAX_BUILTIN_EVENTS]={false};size_t candidateCount=0;
  for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++){
    if(!eventStateEnabled(i)||!eventAllowedInActiveSchedule(i))continue;
    const bool exact=eventEffectiveDateActiveOn(i,night);
    const bool window=!exact&&EVENTS[i].kind==EventKind::Holiday&&(cfg.leadDays||cfg.trailDays)&&eventEffectiveWindowDateActiveOn(i,night,cfg.leadDays,cfg.trailDays);
    if(exact||window){eligible[i]=true;candidateCount++;}
  }
  if(!candidateCount)return 0;
  const int start=cfg.schedule1StartAtDusk?scheduler.civilDuskMinutes(night):cfg.onMinutes;
  int span=(int)cfg.offMinutes-start;if(span<=0)span+=1440;
  const int stride=max(1,span/(8*(int)candidateCount));
  auto mark=[&](int pos){
    tm probe=night;const int absolute=start+pos;probe.tm_mday+=absolute/1440;const int minute=absolute%1440;
    probe.tm_hour=minute/60;probe.tm_min=minute%60;probe.tm_sec=0;probe.tm_isdst=-1;mktime(&probe);
    Theme selected=scheduler.resolve(probe);
    for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++)if(eligible[i]&&!seen[i]){
      if(selected.name==EVENTS[i].name||(selected.name=="Combined monthly events"&&eventEffectiveUsesMonthTier(i)&&eventEffectiveDateActiveOn(i,night)))seen[i]=true;
    }
  };
  for(int pos=0;pos<span;pos+=stride){mark(pos);if((pos&31)==0)yield();}
  mark(span-1);
  size_t count=0;for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++)if(seen[i])count++;return count;
}
static bool tonightOptionById(const tm& night,const String& id,Theme& theme,uint8_t& br,uint8_t& sp){
  bool seen[MAX_BUILTIN_EVENTS];Theme custom;uint8_t cb=100,cs=1;String cid;
  const size_t count=collectTonightOptions(night,seen,&custom,&cb,&cs,&cid);if(!count)return false;
  if(cid.length()){if(id!=cid)return false;theme=custom;br=cb;sp=cs;return true;}
  for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++)if(seen[i]&&id==EVENTS[i].id){theme=effectiveEventTheme(i);br=100;sp=eventOverrides[i].valid?eventOverrides[i].speed:profileEventSpeed(i);return true;}
  return false;
}
static bool splitOverrideHead(const String& head,String* fields,size_t count){int pos=0;for(size_t i=0;i<count;i++){int bar=head.indexOf('|',pos);if(i+1==count){if(bar>=0)return false;fields[i]=head.substring(pos);return true;}if(bar<0)return false;fields[i]=head.substring(pos,bar);pos=bar+1;}return true;}
static String serializeEventOverride(const EventOverrideCfg&o){
  String raw=String("v5|")+(o.valid?"1":"0")+"|"+effectName(o.effect)+"|"+String(o.speed)+"|"+(o.scheduleValid?"1":"0")+"|"+String(o.scheduleMode)+"|"+String(o.scheduleYear)+"|"+String(o.startMonth)+"|"+String(o.startDay)+"|"+String(o.endMonth)+"|"+String(o.endDay)+"|"+(o.customTime?"1":"0")+"|"+String(o.startMinutes)+"|"+String(o.endMinutes)+";";
  if(newLighting()){raw.remove(raw.length()-1);raw+="|"+String(o.paletteOption)+";";raw[1]='6';}
  for(uint8_t c=0;c<o.colorCount;c++){if(c)raw+=",";raw+=colorHex(o.colors[c]);}return raw;
}
static bool writeEventOverride(size_t i,const EventOverrideCfg& next){
  if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return false;String key=eventOverrideKey(i);LightingPreferences p;if(!p.begin("anderson-event",false))return false;
  if(!next.valid&&!next.scheduleValid){String old=p.getString(key.c_str(),"");bool ok=!old.length()||p.remove(key.c_str());bool gone=!p.getString(key.c_str(),"").length();p.end();if(!ok||!gone)return false;eventOverrides[i]=EventOverrideCfg();return true;}
  String raw=serializeEventOverride(next);size_t wrote=p.putString(key.c_str(),raw);String verify=p.getString(key.c_str(),"");p.end();if(wrote!=raw.length()||verify!=raw)return false;eventOverrides[i]=next;return true;
}
static void loadEventOverrides(){
  for(size_t i=0;i<MAX_BUILTIN_EVENTS;i++)eventOverrides[i]=EventOverrideCfg();
  LightingPreferences p;if(!p.begin("anderson-event",true))return;
  for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++){
    String raw=p.getString(eventOverrideKey(i).c_str(),"");if(!raw.length())continue;int sep=raw.indexOf(';');if(sep<1)continue;String head=raw.substring(0,sep);EventOverrideCfg o;
    if(head.startsWith("v5|")||(newLighting()&&head.startsWith("v6|"))){
      String part[15];const bool v6=head.startsWith("v6|");if(!splitOverrideHead(head,part,v6?15:14))continue;if(v6)o.paletteOption=constrain(part[14].toInt(),0,255);o.valid=part[1].toInt()!=0;o.effect=profileEffectFromString(part[2]);o.speed=constrain(part[3].toInt(),1,profileMaxSpeed(2));o.scheduleValid=part[4].toInt()!=0;o.scheduleMode=constrain(part[5].toInt(),0,3);o.scheduleYear=constrain(part[6].toInt(),0,2037);o.startMonth=constrain(part[7].toInt(),0,12);o.startDay=constrain(part[8].toInt(),0,31);o.endMonth=constrain(part[9].toInt(),0,12);o.endDay=constrain(part[10].toInt(),0,31);o.customTime=part[11].toInt()!=0;o.startMinutes=constrain(part[12].toInt(),0,1439);o.endMinutes=constrain(part[13].toInt(),0,1439);
      if(o.scheduleValid&&o.scheduleMode>0&&(!eventMonthDayValid(o.scheduleYear?o.scheduleYear:2028,o.startMonth,o.startDay)||!eventMonthDayValid(o.scheduleYear?o.scheduleYear:2028,o.endMonth,o.endDay)))o.scheduleValid=false;
    }else{
      o.valid=true;
      if(head.startsWith("v4|")){int b1=head.indexOf('|',3);if(b1<0)continue;o.effect=profileEffectFromString(head.substring(3,b1));o.speed=constrain(head.substring(b1+1).toInt(),1,profileMaxSpeed(2));}
      else if(head.startsWith("v3|")){int b1=head.indexOf('|',3);if(b1<0)continue;o.effect=profileEffectFromString(head.substring(3,b1));o.speed=constrain(head.substring(b1+1).toInt(),1,profileMaxSpeed(2));}
      else if(head.startsWith("v2|")){int b1=head.indexOf('|',3),b2=b1<0?-1:head.indexOf('|',b1+1);if(b1<0||b2<0)continue;o.effect=profileEffectFromString(head.substring(3,b1));o.speed=constrain(head.substring(b1+1,b2).toInt(),1,profileMaxSpeed(2));}
      else{int bar=head.indexOf('|');if(bar>0){o.effect=profileEffectFromString(head.substring(0,bar));o.speed=constrain(head.substring(bar+1).toInt(),1,profileMaxSpeed(2));}else{o.effect=profileEffectFromString(head);o.speed=1;}}
      // Legacy Breath values are normalized to Flash by effectFromString.
    }
    String list=raw.substring(sep+1);int pos=0;while(pos<(int)list.length()&&o.colorCount<8){int comma=list.indexOf(',',pos);String v=comma<0?list.substring(pos):list.substring(pos,comma);v.trim();if(v.startsWith("#"))v.remove(0,1);if(v.length())o.colors[o.colorCount++]=strtoul(v.c_str(),nullptr,16);if(comma<0)break;pos=comma+1;}
    if(!o.colorCount){Theme base=themeFromEvent(i);o.colorCount=min((uint8_t)8,base.colorCount);for(uint8_t c=0;c<o.colorCount;c++)o.colors[c]=base.colors[c];}eventOverrides[i]=o;
  }
  p.end();eventScheduleOverrideGeneration++;
}
static bool saveEventOverride(size_t i,const Theme& t,uint8_t sp=1,int option=-1){if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return false;EventOverrideCfg next=eventOverrides[i];next.valid=true;if(option>=0)next.paletteOption=option;next.effect=t.effect;next.speed=constrain(sp,1,profileMaxSpeed(2));next.colorCount=min((uint8_t)8,t.colorCount);for(uint8_t c=0;c<next.colorCount;c++)next.colors[c]=newLighting()?t.colors[c]:andersonCorrectColor(t.colors[c]);return writeEventOverride(i,next);}
static bool saveEventScheduleOverride(size_t i,uint8_t mode,uint16_t year,uint8_t sm,uint8_t sd,uint8_t em,uint8_t ed,bool customTime,uint16_t startMinutes,uint16_t endMinutes){
  if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS||mode>3||year>2037)return false;EventOverrideCfg next=eventOverrides[i];next.scheduleValid=mode>0||customTime;next.scheduleMode=mode;next.scheduleYear=year;next.startMonth=sm;next.startDay=sd;next.endMonth=em;next.endDay=ed;next.customTime=customTime;next.startMinutes=startMinutes;next.endMinutes=endMinutes;
  if(mode>0){int validateYear=year?year:2028;if(!eventMonthDayValid(validateYear,sm,sd)||!eventMonthDayValid(validateYear,em,ed))return false;}
  if(!next.colorCount){Theme base=effectiveEventTheme(i);next.colorCount=min((uint8_t)8,base.colorCount);for(uint8_t c=0;c<next.colorCount;c++)next.colors[c]=base.colors[c];}
  bool ok=writeEventOverride(i,next);if(ok)eventScheduleOverrideGeneration++;return ok;
}
static bool clearEventScheduleOverride(size_t i){if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return false;EventOverrideCfg next=eventOverrides[i];next.scheduleValid=false;next.scheduleMode=0;next.scheduleYear=0;next.startMonth=next.startDay=next.endMonth=next.endDay=0;next.customTime=false;next.startMinutes=next.endMinutes=0;bool ok=writeEventOverride(i,next);if(ok)eventScheduleOverrideGeneration++;return ok;}
static bool clearEventOverride(size_t i){if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return false;bool hadSchedule=eventOverrides[i].scheduleValid;bool ok=writeEventOverride(i,EventOverrideCfg());if(ok&&hadSchedule)eventScheduleOverrideGeneration++;return ok;}

void addTheme(JsonObject o,const Theme&t){o["name"]=t.name;o["effect"]=effectName(t.effect);if(newLighting()){o["variant"]=t.nativeVariant;o["direction"]=t.nativeDirection;o["density"]=t.nativeDensity;o["nativeSpeed"]=t.nativeRate;}JsonArray a=o["colors"].to<JsonArray>();for(int i=0;i<t.colorCount;i++)a.add(colorHex(t.colors[i]));}
String loginPreviewJson(){
  JsonDocument d;d["power"]=power;d["brightness"]=brightness;d["speed"]=speedLevel;JsonObject r=d["running"].to<JsonObject>();r["effect"]=effectName(runningTheme.effect);if(newLighting())r["nativeSpeed"]=runningTheme.nativeRate;JsonArray a=r["colors"].to<JsonArray>();for(int i=0;i<runningTheme.colorCount;i++)a.add(colorHex(runningTheme.colors[i]));
  if(timeValid()){time_t n=time(nullptr);tm l{};localtime_r(&n,&l);d["dawn"]=fmtDisplayTime(scheduler.civilDawnMinutes(l));d["dusk"]=fmtDisplayTime(scheduler.civilDuskMinutes(l));}
  else{d["dawn"]="";d["dusk"]="";}
  String out;serializeJson(d,out);return out;
}
String stateJson(){
  JsonDocument d;d["firmwareVersion"]=ANDERSON_FIRMWARE_VERSION;d["power"]=power;d["sceneHasLightOutput"]=themeHasVisibleColor(runningTheme);d["brightness"]=brightness;d["speed"]=speedLevel;JsonObject r=d["running"].to<JsonObject>();addTheme(r,runningTheme);
  auto&s=store.get();JsonObject cfg=d["settings"].to<JsonObject>();cfg["on"]=fmtTime(s.onMinutes);cfg["off"]=fmtTime(s.offMinutes);cfg["lead"]=s.leadDays;cfg["trail"]=s.trailDays;cfg["overlap"]=s.overlap;cfg["tz"]=s.tz;cfg["scheduler"]=s.schedulerEnabled;cfg["scheduler2"]=s.schedule2Enabled;cfg["schedule1StartAtDusk"]=s.schedule1StartAtDusk;cfg["schedule2End"]=fmtTime(s.schedule2EndMinutes);cfg["schedule2EndAtDawn"]=s.schedule2EndAtDawn;cfg["schedule2Brightness"]=s.schedule2Brightness;
  tm l{};if(timeValid()){time_t n=time(nullptr);localtime_r(&n,&l);uint16_t dawn=scheduler.civilDawnMinutes(l),dusk=scheduler.civilDuskMinutes(l);cfg["dawn"]=fmtDisplayTime(dawn);cfg["dusk"]=fmtDisplayTime(dusk);String s1Start=s.schedule1StartAtDusk?(String("sunset - 15 min (")+fmtDisplayTime(dusk)+")"):fmtDisplayTime(s.onMinutes),s2End=s.schedule2EndAtDawn?(String("sunrise + 15 min (")+fmtDisplayTime(dawn)+")"):fmtDisplayTime(s.schedule2EndMinutes);d["scheduleWindow"]=String("Schedule 1 ")+s1Start+" - "+fmtDisplayTime(s.offMinutes)+" • Schedule 2 "+fmtDisplayTime(s.offMinutes)+" - "+s2End+" at "+String(s.schedule2Brightness)+"%";d["nextEvent"]=scheduler.nextEventLabel(l);
    const String nextLabel=d["nextEvent"].as<String>();
    for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++){
      if(runningTheme.name==EVENTS[i].name){JsonObject link=d["runningEvent"].to<JsonObject>();link["id"]=EVENTS[i].id;link["name"]=EVENTS[i].name;link["year"]=l.tm_year+1900;}
      if(nextLabel.startsWith(String(EVENTS[i].name)+" - ")){JsonObject link=d["nextScheduledEvent"].to<JsonObject>();link["id"]=EVENTS[i].id;link["name"]=EVENTS[i].name;int yy=l.tm_year+1900;if(eventEffectiveStartEpoch(i,yy)<=n)yy++;link["year"]=yy;}
    }
    Theme customRunning;uint8_t customBr=100,customSp=1;String customId;if(resolveCustomSchedule(l,customRunning,customBr,customSp,&customId)&&runningTheme.name==customRunning.name){JsonObject link=d["runningEvent"].to<JsonObject>();link["id"]=customId;link["name"]=customRunning.name;link["year"]=l.tm_year+1900;}

    tm tonight=l;uint16_t tonightStart=s.schedule1StartAtDusk?dusk:s.onMinutes;tonight.tm_hour=tonightStart/60;tonight.tm_min=tonightStart%60;tonight.tm_sec=1;tonight.tm_isdst=-1;mktime(&tonight);
    Theme scheduledTheme;uint8_t scheduledBrightness=100,scheduledSpeed=1;String scheduledCustomId;bool scheduledCustom=resolveCustomSchedule(tonight,scheduledTheme,scheduledBrightness,scheduledSpeed,&scheduledCustomId);int scheduledIndex=-1;
    bool scheduledUpcoming=false;
    if(!scheduledCustom){scheduledTheme=scheduler.resolve(tonight);for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++)if(eventStateEnabled(i)&&eventAllowedInActiveSchedule(i)&&scheduledTheme.name==EVENTS[i].name){scheduledIndex=(int)i;break;}
      if(scheduledIndex<0){for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++){if(!eventStateEnabled(i)||!eventAllowedInActiveSchedule(i)||eventEffectiveUsesMonthTier(i))continue;if(eventEffectiveDateActiveOn(i,tonight)){scheduledIndex=(int)i;break;}}}
      if(scheduledIndex<0&&(s.leadDays||s.trailDays)){for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++){if(!eventStateEnabled(i)||!eventAllowedInActiveSchedule(i)||EVENTS[i].kind!=EventKind::Holiday)continue;if(eventEffectiveWindowDateActiveOn(i,tonight,s.leadDays,s.trailDays)){scheduledIndex=(int)i;break;}}}
      if(scheduledIndex<0){for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++){if(!eventStateEnabled(i)||!eventAllowedInActiveSchedule(i)||!eventEffectiveUsesMonthTier(i))continue;if(eventEffectiveDateActiveOn(i,tonight)){scheduledIndex=(int)i;break;}}}
      if(scheduledIndex<0){time_t best=0;int bestIndex=-1;const int currentYear=l.tm_year+1900;for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++){if(!eventStateEnabled(i)||!eventAllowedInActiveSchedule(i)||eventEffectiveUsesMonthTier(i))continue;for(int yy=currentYear;yy<=currentYear+1;yy++){time_t start=eventEffectiveStartEpoch(i,yy);if(start>n&&(!best||start<best)){best=start;bestIndex=(int)i;}}}if(bestIndex>=0){scheduledIndex=bestIndex;scheduledUpcoming=true;}}}
    JsonObject scheduled=d["scheduledEvent"].to<JsonObject>();if(scheduledCustom){scheduled["name"]=scheduledTheme.name;scheduled["id"]=scheduledCustomId;scheduled["year"]=tonight.tm_year+1900;scheduled["month"]=tonight.tm_mon+1;scheduled["enabled"]=true;scheduled["toggleable"]=false;scheduled["custom"]=true;scheduled["upcoming"]=false;}else if(scheduledIndex>=0){scheduled["name"]=EVENTS[scheduledIndex].name;scheduled["id"]=EVENTS[scheduledIndex].id;scheduled["enabled"]=true;scheduled["toggleable"]=true;scheduled["custom"]=false;scheduled["upcoming"]=scheduledUpcoming;}else{scheduled["name"]="No enabled scheduled event";scheduled["id"]="";scheduled["enabled"]=false;scheduled["toggleable"]=false;scheduled["custom"]=false;scheduled["upcoming"]=false;}
  }else{String s1Start=s.schedule1StartAtDusk?"sunset - 15 min":fmtDisplayTime(s.onMinutes),s2End=s.schedule2EndAtDawn?"sunrise + 15 min":fmtDisplayTime(s.schedule2EndMinutes);d["scheduleWindow"]=String("Schedule 1 ")+s1Start+" - "+fmtDisplayTime(s.offMinutes)+" • Schedule 2 "+fmtDisplayTime(s.offMinutes)+" - "+s2End+" at "+String(s.schedule2Brightness)+"%";d["nextEvent"]="Waiting for time sync";JsonObject scheduled=d["scheduledEvent"].to<JsonObject>();scheduled["name"]="Waiting for time sync";scheduled["id"]="";scheduled["enabled"]=false;scheduled["toggleable"]=false;scheduled["custom"]=false;}
  JsonObject w=d["wifi"].to<JsonObject>();w["ssid"]=WiFi.status()==WL_CONNECTED?WiFi.SSID():"";w["rssi"]=WiFi.status()==WL_CONNECTED?WiFi.RSSI():0;w["ip"]=WiFi.status()==WL_CONNECTED?WiFi.localIP().toString():WiFi.softAPIP().toString();
  JsonObject b=d["ble"].to<JsonObject>();b["connected"]=ble.connected();b["connectedCount"]=ble.connectedCount();b["name"]=ble.name();b["address"]=ble.address();b["protocol"]=ble.protocolName();b["target"]=ble.getTarget();b["scanCompleted"]=ble.scanCompleted();b["scanCount"]=ble.lastScanCount();JsonArray ca=b["controllers"].to<JsonArray>();for(uint8_t i=0;i<2;i++){auto si=ble.slotInfo(i);if(!si.address.length())continue;JsonObject c=ca.add<JsonObject>();c["slot"]=i;c["name"]=si.name;c["address"]=si.address;c["protocol"]=si.protocol;c["connected"]=si.connected;c["attempts"]=si.attempts;c["failures"]=si.failures;c["scanPerformed"]=si.scanPerformed;c["seenInLastScan"]=si.seenInLastScan;c["lastFailure"]=si.lastFailure;c["lastLinkError"]=si.lastLinkError;c["lastServices"]=si.lastServices;c["observedAddressType"]=si.observedAddressType;c["transport"]=ble.usesWled(i)?"wled":"ble";c["savedBleAddress"]=i?s.bleAddress2:s.bleAddress;c["fixed"]=!newLighting();}
  JsonArray wifiLights=d["wled"].to<JsonArray>();
  for(uint8_t i=0;i<2;i++){
    auto wi=ble.wledInfo(i);JsonObject c=wifiLights.add<JsonObject>();
    c["slot"]=i;c["enabled"]=ble.usesWled(i);c["host"]=i?s.wledHost2:s.wledHost;
    c["name"]=i?s.bleName2:s.bleName;c["connected"]=wi.connected;c["deviceName"]=wi.name;
    c["version"]=wi.version;c["pixels"]=wi.pixels;c["error"]=wi.error;
    c["attempts"]=wi.attempts;c["failures"]=wi.failures;
    c["lastSeenSeconds"]=wi.lastSeen?(int32_t)((uint32_t)(millis()-wi.lastSeen)/1000UL):-1;
    c["lastCommandSeconds"]=wi.lastSent?(int32_t)((uint32_t)(millis()-wi.lastSent)/1000UL):-1;
    c["savedBleAddress"]=i?s.bleAddress2:s.bleAddress;
  }
  d["manualOverride"]=manualOverride;if(manualOverride){d["manualOverrideUntil"]=(int64_t)manualOverrideUntil;if(manualOverrideUntil>0){tm manualEnd{};localtime_r(&manualOverrideUntil,&manualEnd);d["manualOverrideUntilLabel"]=fmtDisplayTime((uint16_t)(manualEnd.tm_hour*60+manualEnd.tm_min));}}d["tonightOptionOverride"]=tonightOptionOverride;if(tonightOptionOverride){d["tonightOptionId"]=tonightOptionId;d["tonightOptionUntil"]=(int64_t)tonightOptionUntil;}String out;serializeJson(d,out);return out;
}
void sendJson(const String&s,int code=200){server.sendHeader("Cache-Control","no-store");server.send(code,"application/json",s);}
bool body(JsonDocument&d){if(!bootAllowsControls())return false;DeserializationError e=deserializeJson(d,server.arg("plain"));if(e){server.send(400,"text/plain","Invalid JSON");return false;}return true;}


// ANDERSON_SETTINGS_BACKUP_V3_1_21_TRANSACTIONAL
static constexpr char SETTINGS_BACKUP_NS[]="anderson-bkup";
static constexpr uint8_t SETTINGS_BACKUP_SCHEMA=2;
static constexpr uint32_t SETTINGS_BACKUP_WEEK_SECONDS=7UL*24UL*60UL*60UL;
static constexpr char SETTINGS_BACKUP_FILE0[]="/settings-v2-0.json";
static constexpr char SETTINGS_BACKUP_FILE1[]="/settings-v2-1.json";
static constexpr char SETTINGS_RESTORE_ROLLBACK[]="/settings-restore-rollback.json";
enum : uint8_t {BACKUP_SCHEDULE=1U<<0,BACKUP_CONTROLLERS=1U<<1,BACKUP_CUSTOM=1U<<2,BACKUP_FAVORITES=1U<<3,BACKUP_EVENTS=1U<<4};
static constexpr uint8_t SETTINGS_BACKUP_DEFAULT_MASK=BACKUP_SCHEDULE|BACKUP_CONTROLLERS|BACKUP_CUSTOM|BACKUP_FAVORITES|BACKUP_EVENTS;
static uint32_t settingsBackupLastCheckMs=0;
static uint64_t settingsBackupRetryAfter=0;
static uint8_t settingsBackupFailureCount=0;
static bool settingsBackupFsReady=false;

static uint8_t settingsBackupMask(){LightingPreferences p;if(!p.begin(SETTINGS_BACKUP_NS,true))return SETTINGS_BACKUP_DEFAULT_MASK;uint8_t mask=p.getUChar("mask",SETTINGS_BACKUP_DEFAULT_MASK);p.end();return mask&SETTINGS_BACKUP_DEFAULT_MASK;}
static bool settingsBackupSetMask(uint8_t mask){mask&=SETTINGS_BACKUP_DEFAULT_MASK;LightingPreferences p;if(!p.begin(SETTINGS_BACKUP_NS,false))return false;size_t wrote=p.putUChar("mask",mask);bool ok=wrote>0&&p.getUChar("mask",255)==mask;p.end();return ok;}
static String settingsBackupU64Hex(uint64_t value){char b[17];snprintf(b,sizeof(b),"%016llX",(unsigned long long)value);return String(b);}
static bool settingsBackupParseU64Hex(String text,uint64_t& value){text.trim();if(text.length()!=16)return false;for(size_t i=0;i<text.length();i++)if(!isxdigit((unsigned char)text[i]))return false;value=strtoull(text.c_str(),nullptr,16);return true;}
static uint32_t settingsBackupFnvAdd(uint32_t h,const String& s){for(size_t i=0;i<s.length();i++){h^=(uint8_t)s[i];h*=16777619u;}h^=0xFF;h*=16777619u;return h;}
static String settingsBackupReadFile(const char* path){File f=SPIFFS.open(lightingBackupPath(path),"r");if(!f)return "";String raw;raw.reserve(f.size()+1);while(f.available())raw+=(char)f.read();f.close();return raw;}
static bool settingsBackupValidColor(String c){c.trim();if(c.startsWith("#"))c.remove(0,1);if(c.length()!=6)return false;for(size_t i=0;i<6;i++)if(!isxdigit((unsigned char)c[i]))return false;return true;}
static bool settingsBackupKnownTheme(const String& s){return s=="1"||s=="3.0.28"||s=="3.0.29"||(newLighting()&&s=="major16");}
static bool settingsBackupValidateSchedule(const String& raw){JsonDocument d;if(deserializeJson(d,raw)||!d.is<JsonObject>())return false;String tz=d["tz"]|String("");int on=d["on"]|-1,off=d["off"]|-1,lead=d["lead"]|-1,trail=d["trail"]|-1,overlap=d["overlap"]|-1,s2end=d["schedule2End"]|360,s2bright=d["schedule2Brightness"]|10;String theme=d["eventColorTheme"]|String("");return tz.length()>0&&tz.length()<=80&&on>=0&&on<1440&&off>=0&&off<1440&&lead>=0&&lead<=14&&trail>=0&&trail<=7&&overlap>=0&&overlap<=2&&s2end>=0&&s2end<1440&&s2bright>=1&&s2bright<=100&&!d["scheduler"].isNull()&&!d["scheduler2"].isNull()&&settingsBackupKnownTheme(theme);}
static bool settingsBackupValidateControllers(const String& raw){JsonDocument d;if(deserializeJson(d,raw)||!d.is<JsonObject>())return false;String a1=d["addr1"]|String(""),a2=d["addr2"]|String(""),n1=d["name1"]|String(""),n2=d["name2"]|String("");int p1=d["proto1"]|-1,p2=d["proto2"]|-1,pixels=d["pixels"]|-1;return a1.length()<=32&&a2.length()<=32&&n1.length()<=80&&n2.length()<=80&&p1>=0&&p1<=255&&p2>=0&&p2<=255&&pixels>=1&&pixels<=2000&&
  (d["wledHost1"].isNull()||(d["wledHost1"].is<String>()&&(!d["wledHost1"].as<String>().length()||validWledHost(d["wledHost1"].as<String>().c_str()))))&&
  (d["wledHost2"].isNull()||(d["wledHost2"].is<String>()&&(!d["wledHost2"].as<String>().length()||validWledHost(d["wledHost2"].as<String>().c_str()))))&&
  (d["wledEnabled1"].isNull()||d["wledEnabled1"].is<bool>())&&(d["wledEnabled2"].isNull()||d["wledEnabled2"].is<bool>())&&
  (!(d["wledEnabled1"]|false)||d["wledHost1"].as<String>().length())&&(!(d["wledEnabled2"]|false)||d["wledHost2"].as<String>().length())&&
  (!((d["wledEnabled1"]|false)&&(d["wledEnabled2"]|false))||!d["wledHost1"].as<String>().equalsIgnoreCase(d["wledHost2"].as<String>()));}
static bool settingsBackupValidateCustom(const String& lightsRaw,const String& schedulesRaw){JsonDocument lights,schedules;if(deserializeJson(lights,lightsRaw)||!lights.is<JsonArray>()||deserializeJson(schedules,schedulesRaw)||!schedules.is<JsonArray>())return false;JsonArray la=lights.as<JsonArray>(),sa=schedules.as<JsonArray>();if(la.size()>12||sa.size()>32)return false;for(JsonObject o:la){String id=o["id"]|String(""),name=o["name"]|String(""),effect=o["effect"]|String("");int brightness=o["brightness"]|100,speed=o["speed"]|1;if(!id.length()||id.length()>24||!name.length()||name.length()>64||!effect.length()||effect.length()>24||brightness<1||brightness>100||speed<1||speed>profileMaxSpeed()||!o["colors"].is<JsonArray>())return false;JsonArray colors=o["colors"].as<JsonArray>();if(!colors.size()||colors.size()>8)return false;for(JsonVariant v:colors)if(!settingsBackupValidColor(v.as<String>()))return false;}for(JsonObject o:sa){String id=o["id"]|String(""),preset=o["presetId"]|String("");int month=o["month"]|0,day=o["day"]|0,year=o["year"]|0;if(!id.length()||id.length()>24||!preset.length()||month<1||month>12||day<1||day>31||year<0||year>9999)return false;bool found=false;for(JsonObject p:la)if(p["id"].as<String>()==preset){found=true;break;}if(!found)return false;}return true;}
static bool settingsBackupValidateColors(const String& raw){JsonDocument d;if(deserializeJson(d,raw)||!d.is<JsonArray>())return false;JsonArray a=d.as<JsonArray>();if(!a.size()||a.size()>32)return false;for(JsonVariant v:a)if(!settingsBackupValidColor(v.as<String>()))return false;return true;}
static bool settingsBackupValidateOverrideRaw(const String& raw){if(!raw.length()||raw.length()>240)return false;int sep=raw.indexOf(';');if(sep<1||sep>(newLighting()?100:64))return false;String list=raw.substring(sep+1);int pos=0,count=0;while(pos<=(int)list.length()){int comma=list.indexOf(',',pos);String token=comma<0?list.substring(pos):list.substring(pos,comma);token.trim();if(!settingsBackupValidColor(token))return false;if(++count>8)return false;if(comma<0)break;pos=comma+1;}return count>0;}
static uint32_t settingsBackupChecksum(JsonDocument& d){uint32_t h=2166136261u;h=settingsBackupFnvAdd(h,String((unsigned)(d["schema"]|0)));h=settingsBackupFnvAdd(h,String((unsigned)(d["mask"]|0)));h=settingsBackupFnvAdd(h,d["created"]|String(""));h=settingsBackupFnvAdd(h,d["lastAutomatic"]|String(""));h=settingsBackupFnvAdd(h,d["generation"]|String(""));h=settingsBackupFnvAdd(h,(d["automatic"]|false)?String("1"):String("0"));for(const char* key:{"schedule","controllers","lights","csched","colors"})h=settingsBackupFnvAdd(h,d[key]|String(""));if(d["events"].is<JsonObject>()){JsonObject e=d["events"].as<JsonObject>();for(const char* key:{"enabled","favorites"})if(e[key].is<JsonArray>())for(JsonVariant v:e[key].as<JsonArray>())h=settingsBackupFnvAdd(h,v.as<String>());if(e["categories"].is<String>())h=settingsBackupFnvAdd(h,e["categories"].as<String>());JsonObject overrides=e["overrides"].as<JsonObject>();for(size_t i=0;i<MAX_BUILTIN_EVENTS;i++){String key=String("e")+String((unsigned)i);if(overrides[key].isNull())continue;h=settingsBackupFnvAdd(h,key);h=settingsBackupFnvAdd(h,overrides[key].as<String>());}}return h;}
static bool settingsBackupValidateDocument(JsonDocument& d){if(!d.is<JsonObject>()||(d["schema"]|0)!=SETTINGS_BACKUP_SCHEMA)return false;uint8_t mask=(d["mask"]|0)&SETTINGS_BACKUP_DEFAULT_MASK;if(!mask||mask!=(d["mask"]|0))return false;uint64_t scratch=0;if(!settingsBackupParseU64Hex(d["created"]|String(""),scratch)||!settingsBackupParseU64Hex(d["lastAutomatic"]|String(""),scratch)||!settingsBackupParseU64Hex(d["generation"]|String(""),scratch))return false;uint32_t expected=d["checksum"]|0u;if(!expected||expected!=settingsBackupChecksum(d))return false;if((mask&BACKUP_SCHEDULE)&&(!d["schedule"].is<String>()||!settingsBackupValidateSchedule(d["schedule"].as<String>())))return false;if((mask&BACKUP_CONTROLLERS)&&(!d["controllers"].is<String>()||!settingsBackupValidateControllers(d["controllers"].as<String>())))return false;if((mask&BACKUP_CUSTOM)&&(!d["lights"].is<String>()||!d["csched"].is<String>()||!settingsBackupValidateCustom(d["lights"].as<String>(),d["csched"].as<String>())))return false;if((mask&BACKUP_FAVORITES)&&(!d["colors"].is<String>()||!settingsBackupValidateColors(d["colors"].as<String>())))return false;if(mask&BACKUP_EVENTS){if(!d["events"].is<JsonObject>())return false;JsonObject e=d["events"].as<JsonObject>();if(!e["enabled"].is<JsonArray>()||!e["favorites"].is<JsonArray>())return false;JsonArray en=e["enabled"].as<JsonArray>(),fav=e["favorites"].as<JsonArray>();if(en.size()!=EVENT_STATE_WORDS||fav.size()!=EVENT_STATE_WORDS)return false;for(JsonVariant v:en)if(!settingsBackupParseU64Hex(v.as<String>(),scratch))return false;for(JsonVariant v:fav)if(!settingsBackupParseU64Hex(v.as<String>(),scratch))return false;if(!e["categories"].isNull()&&(!e["categories"].is<String>()||!settingsBackupParseU64Hex(e["categories"].as<String>(),scratch)))return false;if(!e["overrides"].is<JsonObject>())return false;JsonObject overrides=e["overrides"].as<JsonObject>();for(JsonPair kv:overrides){String key=kv.key().c_str();if(!key.startsWith("e"))return false;int idx=key.substring(1).toInt();if(idx<0||idx>=(int)MAX_BUILTIN_EVENTS||key!=String("e")+String((unsigned)idx)||!settingsBackupValidateOverrideRaw(kv.value().as<String>()))return false;}}return true;}
static bool settingsBackupReadDocument(const char* path,JsonDocument& d){String raw=settingsBackupReadFile(path);if(!raw.length()||deserializeJson(d,raw))return false;return settingsBackupValidateDocument(d);}
static bool settingsBackupWriteDocument(const char* path,JsonDocument& d){if(!settingsBackupFsReady||!settingsBackupValidateDocument(d))return false;String raw;serializeJson(d,raw);if(raw.length()>120000)return false;SPIFFS.remove(lightingBackupPath(path));File f=SPIFFS.open(lightingBackupPath(path),"w");if(!f)return false;size_t wrote=f.print(raw);f.flush();f.close();if(wrote!=raw.length())return false;JsonDocument verify;return settingsBackupReadDocument(path,verify);}
static const char* settingsBackupSlotPath(uint8_t slot){return slot?SETTINGS_BACKUP_FILE1:SETTINGS_BACKUP_FILE0;}
static uint8_t settingsBackupActiveMarker(){LightingPreferences p;if(!p.begin(SETTINGS_BACKUP_NS,true))return 255;uint8_t slot=p.getUChar("active",255);p.end();return slot;}
static bool settingsBackupCommitActive(uint8_t slot){LightingPreferences p;if(!p.begin(SETTINGS_BACKUP_NS,false))return false;size_t wrote=p.putUChar("active",slot);bool ok=wrote>0&&p.getUChar("active",255)==slot;p.end();return ok;}
static bool settingsBackupLoadActive(JsonDocument& d,uint8_t* slotOut=nullptr){uint8_t marked=settingsBackupActiveMarker();if(marked<2&&settingsBackupReadDocument(settingsBackupSlotPath(marked),d)){if(slotOut)*slotOut=marked;return true;}JsonDocument a,b;bool va=settingsBackupReadDocument(SETTINGS_BACKUP_FILE0,a),vb=settingsBackupReadDocument(SETTINGS_BACKUP_FILE1,b);if(!va&&!vb)return false;uint8_t slot=va?0:1;if(va&&vb){uint64_t ga=0,gb=0;settingsBackupParseU64Hex(a["generation"]|String(""),ga);settingsBackupParseU64Hex(b["generation"]|String(""),gb);slot=gb>ga?1:0;}d.clear();if(!settingsBackupReadDocument(settingsBackupSlotPath(slot),d))return false;if(slotOut)*slotOut=slot;return true;}
static bool settingsBackupRecordAttempt(bool ok){LightingPreferences p;if(!p.begin(SETTINGS_BACKUP_NS,false))return false;uint64_t now=timeValid()?(uint64_t)time(nullptr):0;size_t a=p.putBool("lastok",ok),b=p.putULong64("attempt",now);bool verified=a>0&&b>0&&p.getBool("lastok",!ok)==ok&&p.getULong64("attempt",~now)==now;p.end();return verified;}
static bool settingsBackupSetRestorePending(bool pending){LightingPreferences p;if(!p.begin(SETTINGS_BACKUP_NS,false))return false;size_t wrote=p.putBool("restorepend",pending);bool ok=wrote>0&&p.getBool("restorepend",!pending)==pending;p.end();return ok;}
static bool settingsBackupRestorePending(){LightingPreferences p;if(!p.begin(SETTINGS_BACKUP_NS,true))return false;bool pending=p.getBool("restorepend",false);p.end();return pending;}
static bool settingsBackupPersistRetry(uint64_t after,uint8_t failures){LightingPreferences p;if(!p.begin(SETTINGS_BACKUP_NS,false))return false;size_t a=p.putULong64("retry",after),b=p.putUChar("failcount",failures);bool ok=a>0&&b>0&&p.getULong64("retry",~after)==after&&p.getUChar("failcount",255)==failures;p.end();return ok;}
static bool settingsBackupCapture(uint8_t mask,bool automatic,uint64_t lastAutomatic,uint64_t generation,JsonDocument& d){mask&=SETTINGS_BACKUP_DEFAULT_MASK;if(!mask)return false;d.clear();d["schema"]=SETTINGS_BACKUP_SCHEMA;d["mask"]=mask;uint64_t now=timeValid()?(uint64_t)time(nullptr):0;d["created"]=settingsBackupU64Hex(now);d["lastAutomatic"]=settingsBackupU64Hex(automatic?now:lastAutomatic);d["generation"]=settingsBackupU64Hex(generation);d["automatic"]=automatic;if(mask&BACKUP_SCHEDULE){auto&a=store.get();JsonDocument x;x["tz"]=a.tz;x["on"]=a.onMinutes;x["off"]=a.offMinutes;x["lead"]=a.leadDays;x["trail"]=a.trailDays;x["overlap"]=a.overlap;x["scheduler"]=a.schedulerEnabled;x["scheduler2"]=a.schedule2Enabled;x["schedule1StartAtDusk"]=a.schedule1StartAtDusk;x["schedule2End"]=a.schedule2EndMinutes;x["schedule2EndAtDawn"]=a.schedule2EndAtDawn;x["schedule2Brightness"]=a.schedule2Brightness;x["eventColorTheme"]=eventColorThemeId(activeEventColorTheme);String raw;serializeJson(x,raw);if(!settingsBackupValidateSchedule(raw))return false;d["schedule"]=raw;}if(mask&BACKUP_CONTROLLERS){auto&a=store.get();JsonDocument x;x["addr1"]=a.bleAddress;x["name1"]=a.bleName;x["proto1"]=a.bleProtocol;x["addr2"]=a.bleAddress2;x["name2"]=a.bleName2;x["proto2"]=a.bleProtocol2;x["pixels"]=a.pixelCount;x["wledHost1"]=a.wledHost;x["wledHost2"]=a.wledHost2;x["wledEnabled1"]=a.wledEnabled;x["wledEnabled2"]=a.wledEnabled2;String raw;serializeJson(x,raw);if(!settingsBackupValidateControllers(raw))return false;d["controllers"]=raw;}if(mask&BACKUP_CUSTOM){String lights=presetStoreRaw(),schedules=scheduleStoreRaw();if(!settingsBackupValidateCustom(lights,schedules))return false;d["lights"]=lights;d["csched"]=schedules;}if(mask&BACKUP_FAVORITES){LightingPreferences p;if(!p.begin("anderson-colors",true))return false;String colors=p.getString("saved","[]");p.end();if(!settingsBackupValidateColors(colors))return false;d["colors"]=colors;}if(mask&BACKUP_EVENTS){JsonObject e=d["events"].to<JsonObject>();JsonArray en=e["enabled"].to<JsonArray>(),fav=e["favorites"].to<JsonArray>();uint64_t ew[EVENT_STATE_WORDS]={0},fw[EVENT_STATE_WORDS]={0};for(size_t i=0;i<MAX_BUILTIN_EVENTS;i++){if(eventStateEnabled(i))ew[i/64]|=1ULL<<(i%64);if(eventStateFavorite(i))fw[i/64]|=1ULL<<(i%64);}for(size_t w=0;w<EVENT_STATE_WORDS;w++){en.add(settingsBackupU64Hex(ew[w]));fav.add(settingsBackupU64Hex(fw[w]));}e["categories"]=settingsBackupU64Hex(eventCategoryMask());JsonObject ov=e["overrides"].to<JsonObject>();LightingPreferences p;if(!p.begin("anderson-event",true))return false;for(size_t i=0;i<MAX_BUILTIN_EVENTS;i++){String key=String("e")+String((unsigned)i),raw=p.getString(key.c_str(),"");if(raw.length()){if(!settingsBackupValidateOverrideRaw(raw)){p.end();return false;}ov[key]=raw;}}p.end();}d["checksum"]=settingsBackupChecksum(d);return settingsBackupValidateDocument(d);}
static bool settingsBackupMigrateLegacy(){JsonDocument current;if(settingsBackupLoadActive(current))return true;LightingPreferences b;if(!b.begin(SETTINGS_BACKUP_NS,true))return false;if(b.getUChar("schema",0)!=1||!b.isKey("last")||!b.getBool("lastok",false)){b.end();return false;}uint8_t mask=b.getUChar("snapmask",0)&SETTINGS_BACKUP_DEFAULT_MASK;uint64_t last=b.getULong64("last",0),lastauto=b.getULong64("lastauto",0);JsonDocument d;d["schema"]=SETTINGS_BACKUP_SCHEMA;d["mask"]=mask;d["created"]=settingsBackupU64Hex(last);d["lastAutomatic"]=settingsBackupU64Hex(lastauto);d["generation"]=settingsBackupU64Hex(1);d["automatic"]=false;if(mask&BACKUP_SCHEDULE)d["schedule"]=b.getString("schedule","");if(mask&BACKUP_CONTROLLERS)d["controllers"]=b.getString("controllers","");if(mask&BACKUP_CUSTOM){d["lights"]=b.getString("lights","[]");d["csched"]=b.getString("csched","[]");}if(mask&BACKUP_FAVORITES)d["colors"]=b.getString("colors","[]");if(mask&BACKUP_EVENTS){JsonObject e=d["events"].to<JsonObject>();JsonArray en=e["enabled"].to<JsonArray>(),fav=e["favorites"].to<JsonArray>();for(size_t w=0;w<EVENT_STATE_WORDS;w++){String bek=String("ben")+String((unsigned)w),bfk=String("bfv")+String((unsigned)w);en.add(settingsBackupU64Hex(b.getULong64(bek.c_str(),UINT64_MAX)));fav.add(settingsBackupU64Hex(b.getULong64(bfk.c_str(),0)));}JsonObject ov=e["overrides"].to<JsonObject>();for(size_t i=0;i<MAX_BUILTIN_EVENTS;i++){String sk=String("be")+String((unsigned)i);if(!b.isKey(sk.c_str()))continue;String raw=b.getString(sk.c_str(),"");if(raw.length())ov[String("e")+String((unsigned)i)]=raw;}}b.end();d["checksum"]=settingsBackupChecksum(d);if(!settingsBackupValidateDocument(d)||!settingsBackupWriteDocument(SETTINGS_BACKUP_FILE0,d)||!settingsBackupCommitActive(0))return false;return true;}
static bool createSettingsBackup(bool automatic){const uint8_t mask=settingsBackupMask();if(!mask||!settingsBackupFsReady){settingsBackupRecordAttempt(false);return false;}JsonDocument active;uint8_t activeSlot=255;uint64_t lastAuto=0,generation=0;if(settingsBackupLoadActive(active,&activeSlot)){settingsBackupParseU64Hex(active["lastAutomatic"]|String(""),lastAuto);settingsBackupParseU64Hex(active["generation"]|String(""),generation);}uint8_t target=activeSlot==0?1:0;JsonDocument next;if(!settingsBackupCapture(mask,automatic,lastAuto,generation+1,next)||!settingsBackupWriteDocument(settingsBackupSlotPath(target),next)||!settingsBackupCommitActive(target)){settingsBackupRecordAttempt(false);return false;}bool meta=settingsBackupRecordAttempt(true);if(automatic){settingsBackupFailureCount=0;settingsBackupRetryAfter=0;meta=settingsBackupPersistRetry(0,0)&&meta;}return meta;}
static bool settingsBackupApply(JsonDocument& d,uint8_t mask){if(!settingsBackupValidateDocument(d))return false;uint8_t available=(d["mask"]|0)&SETTINGS_BACKUP_DEFAULT_MASK;mask&=available;if(!mask)return false;if(mask&BACKUP_SCHEDULE){JsonDocument x;if(deserializeJson(x,d["schedule"].as<String>())||!x.is<JsonObject>())return false;AppSettings a=store.get();a.tz=x["tz"]|a.tz;a.onMinutes=x["on"]|a.onMinutes;a.offMinutes=x["off"]|a.offMinutes;a.leadDays=x["lead"]|a.leadDays;a.trailDays=x["trail"]|a.trailDays;a.overlap=x["overlap"]|a.overlap;a.schedulerEnabled=x["scheduler"]|a.schedulerEnabled;a.schedule2Enabled=x["scheduler2"]|a.schedule2Enabled;a.schedule1StartAtDusk=x["schedule1StartAtDusk"]|a.schedule1StartAtDusk;a.schedule2EndMinutes=x["schedule2End"]|a.schedule2EndMinutes;a.schedule2EndAtDawn=x["schedule2EndAtDawn"]|a.schedule2EndAtDawn;a.schedule2Brightness=x["schedule2Brightness"]|a.schedule2Brightness;String theme=x["eventColorTheme"]|String("");EventColorTheme t=newLighting()&&theme=="major16"?EventColorTheme::MajorExpanded:theme=="1"?EventColorTheme::MajorUS:(theme=="3.0.28"?EventColorTheme::V3028:EventColorTheme::V3029);if(!setEventColorTheme(t)||!store.saveSettings(a))return false;}if(mask&BACKUP_CONTROLLERS){JsonDocument x;if(deserializeJson(x,d["controllers"].as<String>())||!x.is<JsonObject>())return false;auto&a=store.get();a.bleAddress=x["addr1"]|String("");a.bleName=x["name1"]|String("");a.bleProtocol=x["proto1"]|0;a.bleAddress2=x["addr2"]|String("");a.bleName2=x["name2"]|String("");a.bleProtocol2=x["proto2"]|0;a.pixelCount=x["pixels"]|100;a.wledHost=x["wledHost1"]|a.wledHost;a.wledHost2=x["wledHost2"]|a.wledHost2;a.wledEnabled=x["wledEnabled1"]|a.wledEnabled;a.wledEnabled2=x["wledEnabled2"]|a.wledEnabled2;if(!store.saveBle()||!store.saveWled(a))return false;}if(mask&BACKUP_CUSTOM){String lights=d["lights"].as<String>(),schedules=d["csched"].as<String>();if(!settingsBackupValidateCustom(lights,schedules)||!customFileWrite("/custom_lights.json",lights)||!customFileWrite("/custom_schedules.json",schedules))return false;}if(mask&BACKUP_FAVORITES){String colors=d["colors"].as<String>();if(!settingsBackupValidateColors(colors))return false;LightingPreferences p;if(!p.begin("anderson-colors",false))return false;size_t wrote=p.putString("saved",colors);bool ok=wrote==colors.length()&&p.getString("saved","")==colors;p.end();if(!ok)return false;loadEventColorPresetOverrides();}if(mask&BACKUP_EVENTS){JsonObject e=d["events"].as<JsonObject>();uint64_t en[EVENT_STATE_WORDS]={0},fav[EVENT_STATE_WORDS]={0};size_t w=0;for(JsonVariant v:e["enabled"].as<JsonArray>()){if(w>=EVENT_STATE_WORDS||!settingsBackupParseU64Hex(v.as<String>(),en[w]))return false;w++;}w=0;for(JsonVariant v:e["favorites"].as<JsonArray>()){if(w>=EVENT_STATE_WORDS||!settingsBackupParseU64Hex(v.as<String>(),fav[w]))return false;w++;}for(size_t i=0;i<MAX_BUILTIN_EVENTS;i++){bool wantEn=(en[i/64]>>(i%64))&1ULL,wantFav=(fav[i/64]>>(i%64))&1ULL;if(!eventStateSetEnabled(i,wantEn)||!eventStateSetFavorite(i,wantFav))return false;}if(e["categories"].is<String>()){uint64_t cm=0;if(!settingsBackupParseU64Hex(e["categories"].as<String>(),cm))return false;for(uint8_t c=0;c<EVENT_CATEGORY_COUNT;c++)if(!eventCategorySetEnabled(c,(cm&(1ULL<<c))!=0))return false;}LightingPreferences p;if(!p.begin("anderson-event",false))return false;if(!p.clear()){p.end();return false;}JsonObject ov=e["overrides"].as<JsonObject>();for(size_t i=0;i<MAX_BUILTIN_EVENTS;i++){String key=String("e")+String((unsigned)i);if(ov[key].isNull())continue;String raw=ov[key].as<String>();size_t wrote=p.putString(key.c_str(),raw);if(wrote!=raw.length()||p.getString(key.c_str(),"")!=raw){p.end();return false;}}p.end();loadEventOverrides();}if(mask&BACKUP_SCHEDULE)configTzTime(store.get().tz.c_str(),"pool.ntp.org","time.nist.gov");customScheduleRefreshPending=true;customScheduleRefreshAt=millis()+250;return true;}
static bool restoreSettingsBackup(){if(!settingsBackupFsReady)return false;JsonDocument target;if(!settingsBackupLoadActive(target)||!settingsBackupValidateDocument(target))return false;JsonDocument prior;uint64_t gen=0;settingsBackupParseU64Hex(target["generation"]|String(""),gen);if(!settingsBackupCapture(SETTINGS_BACKUP_DEFAULT_MASK,false,0,gen+1,prior)||!settingsBackupWriteDocument(SETTINGS_RESTORE_ROLLBACK,prior)||!settingsBackupSetRestorePending(true))return false;uint8_t mask=(target["mask"]|0)&SETTINGS_BACKUP_DEFAULT_MASK;if(settingsBackupApply(target,mask)){if(!settingsBackupSetRestorePending(false))return false;SPIFFS.remove(lightingBackupPath(SETTINGS_RESTORE_ROLLBACK));return true;}JsonDocument rollback;bool recovered=settingsBackupReadDocument(SETTINGS_RESTORE_ROLLBACK,rollback)&&settingsBackupApply(rollback,SETTINGS_BACKUP_DEFAULT_MASK);if(recovered){settingsBackupSetRestorePending(false);SPIFFS.remove(lightingBackupPath(SETTINGS_RESTORE_ROLLBACK));}return false;}
static bool settingsBackupRecoverPendingRestore(){if(!settingsBackupRestorePending())return true;JsonDocument rollback;if(!settingsBackupReadDocument(SETTINGS_RESTORE_ROLLBACK,rollback))return false;if(!settingsBackupApply(rollback,SETTINGS_BACKUP_DEFAULT_MASK))return false;if(!settingsBackupSetRestorePending(false))return false;SPIFFS.remove(lightingBackupPath(SETTINGS_RESTORE_ROLLBACK));return true;}
static void settingsBackupInitialize(){settingsBackupFsReady=SPIFFS.begin(false);if(!settingsBackupFsReady&&!newLighting())settingsBackupFsReady=SPIFFS.begin(true);if(!settingsBackupFsReady)return;settingsBackupMigrateLegacy();LightingPreferences p;if(p.begin(SETTINGS_BACKUP_NS,true)){settingsBackupRetryAfter=p.getULong64("retry",0);settingsBackupFailureCount=p.getUChar("failcount",0);p.end();}settingsBackupRecoverPendingRestore();}
static String settingsBackupStatusJson(){JsonDocument snap;bool has=settingsBackupLoadActive(snap);uint8_t mask=settingsBackupMask(),snapMask=has?((snap["mask"]|0)&SETTINGS_BACKUP_DEFAULT_MASK):0;uint64_t last=0,lastauto=0,attempt=0;if(has){settingsBackupParseU64Hex(snap["created"]|String(""),last);settingsBackupParseU64Hex(snap["lastAutomatic"]|String(""),lastauto);}bool lastok=has;LightingPreferences p;if(p.begin(SETTINGS_BACKUP_NS,true)){lastok=p.getBool("lastok",has);attempt=p.getULong64("attempt",0);p.end();}JsonDocument d;d["schema"]=SETTINGS_BACKUP_SCHEMA;d["backend"]="SPIFFS dual-generation";d["mask"]=mask;d["snapshotMask"]=snapMask;d["hasBackup"]=has;d["lastBackup"]=last;d["lastAutomatic"]=lastauto;d["nextAutomatic"]=lastauto?lastauto+SETTINGS_BACKUP_WEEK_SECONDS:0;d["intervalDays"]=7;d["lastOk"]=lastok;d["lastAttempt"]=attempt;d["retryAfter"]=settingsBackupRetryAfter;d["failureCount"]=settingsBackupFailureCount;d["restorePending"]=settingsBackupRestorePending();d["storageReady"]=settingsBackupFsReady;String out;serializeJson(d,out);return out;}
static void maybeWeeklySettingsBackup(){if(!timeValid()||firmwareOperationBusy()||!settingsBackupFsReady)return;uint32_t ms=millis();if(settingsBackupLastCheckMs&&(uint32_t)(ms-settingsBackupLastCheckMs)<60000UL)return;settingsBackupLastCheckMs=ms;if(!settingsBackupMask())return;uint64_t now=(uint64_t)time(nullptr);if(settingsBackupRetryAfter&&now<settingsBackupRetryAfter)return;JsonDocument snap;uint64_t lastauto=0;if(settingsBackupLoadActive(snap))settingsBackupParseU64Hex(snap["lastAutomatic"]|String(""),lastauto);if(lastauto&&now<lastauto+SETTINGS_BACKUP_WEEK_SECONDS)return;if(createSettingsBackup(true))return;if(settingsBackupFailureCount<6)settingsBackupFailureCount++;uint64_t delaySeconds=300ULL<<(settingsBackupFailureCount?settingsBackupFailureCount-1:0);if(delaySeconds>21600ULL)delaySeconds=21600ULL;settingsBackupRetryAfter=now+delaySeconds;settingsBackupPersistRetry(settingsBackupRetryAfter,settingsBackupFailureCount);}

void applyRunning(bool force=false){
  if(runningTheme.effect==Effect::Breath)runningTheme.effect=Effect::Strobe;
  if(!power){ble.setPower(false);return;}
  if(themeHasVisibleColor(runningTheme)){lastVisibleTheme=runningTheme;hasLastVisibleTheme=true;}
  ble.applyTheme(runningTheme,brightness,speedLevel,millis(),force);
}
static void recordSceneState(const char* source){
  AndersonDiagnostics::recordScene(source,runningTheme.name.c_str(),effectName(runningTheme.effect),
      runningTheme.colors,runningTheme.colorCount,power,brightness,speedLevel,(int8_t)ble.getTarget());
}
void evaluateSchedule(bool force=false,const char* cause="scheduler"){
  if(!timeValid())return;time_t n=time(nullptr);
  if(tonightOptionOverride){
    if(n<tonightOptionUntil){if(force)applyRunning(true);return;}
    tonightOptionOverride=false;tonightOptionUntil=0;tonightOptionId="";
  }
  if(favoriteOverride){
    if(!manualOverrideUntil){manualOverrideUntil=nextFavoritePowerBoundary(n);saveFavoriteOverride();}
    if(n<manualOverrideUntil){if(force)applyRunning(true);return;}
    clearFavoriteOverride();manualOverride=false;manualOverrideUntil=0;
  }
  if(manualOverride){if(!manualOverrideUntil){manualOverrideUntil=nextPlannedScheduleChange(n);if(force)applyRunning(true);return;}if(n<manualOverrideUntil){if(force)applyRunning(true);return;}manualOverride=false;manualOverrideUntil=0;}tm l{};localtime_r(&n,&l);auto&s=store.get();uint8_t previousBrightness=brightness,previousSpeed=speedLevel;
  ble.setTarget(0);brightness=100;speedLevel=1;bool schedule1Active=s.schedulerEnabled&&scheduler.inRunWindow(l);bool schedule2Active=s.schedule2Enabled&&scheduler.inSchedule2Window(l);if(!schedule1Active&&!schedule2Active){const bool changed=power;if(power){power=false;ble.setPower(false);}if(changed||force)recordSceneState(cause);return;}
  tm themeLocal=l;if(schedule2Active&&!schedule1Active){int mins=l.tm_hour*60+l.tm_min;uint16_t schedule1Start=s.schedule1StartAtDusk?scheduler.civilDuskMinutes(l):s.onMinutes;if(mins<schedule1Start){themeLocal.tm_mday-=1;themeLocal.tm_isdst=-1;mktime(&themeLocal);}}
  Theme t;uint8_t cb=100,cs=1;if(resolveCustomSchedule(themeLocal,t,cb,cs)){brightness=cb;speedLevel=cs;}else{scheduledEventSpeedHint=1;t=scheduler.resolve(themeLocal);speedLevel=scheduledEventSpeedHint;}if(schedule2Active&&!schedule1Active)brightness=s.schedule2Brightness;const bool scheduledPower=themeHasVisibleColor(t);
  bool changed=power!=scheduledPower||runningTheme.name!=t.name||runningTheme.effect!=t.effect||runningTheme.colorCount!=t.colorCount||previousBrightness!=brightness||previousSpeed!=speedLevel;
  if(!changed)for(uint8_t i=0;i<t.colorCount&&i<8;i++)if(runningTheme.colors[i]!=t.colors[i]){changed=true;break;}
  power=scheduledPower;runningTheme=t;
  if(!power){ble.setPower(false);if(changed||force)recordSceneState(cause);return;}
  if(changed){AndersonDiagnostics::record(12,-1,(power?1:0)|((int32_t)brightness<<8),runningTheme.name.c_str());}
  if(changed||force){applyRunning(true);recordSceneState(cause);}
}
void startAP(){
  WiFi.mode(WIFI_AP_STA);WiFi.setTxPower(WIFI_TX_VALUES[wifiTxIndex]);WiFi.softAP("AndersonHome-Setup","andersonhome");setupAP=true;
}
void connectWiFi(){
  auto&s=store.get();WiFi.mode(WIFI_STA);WiFi.setTxPower(WIFI_TX_VALUES[wifiTxIndex]);WiFi.setSleep(false);WiFi.setAutoReconnect(true);
  if(!s.ssid.length()){startAP();return;}WiFi.begin(s.ssid.c_str(),s.password.c_str());
  uint32_t start=millis();while(WiFi.status()!=WL_CONNECTED && millis()-start<18000){delay(250);}
  if(WiFi.status()==WL_CONNECTED){wifiWasConnected=true;setupAP=false;configTzTime(s.tz.c_str(),"pool.ntp.org","time.nist.gov");}
  else{startAP();}
  lastWiFiRetry=millis();
}
void setupMdns(){
  if(MDNS.begin("anderson-home")){MDNS.setInstanceName("Anderson Home");MDNS.addService("http","tcp",80);}
}
static void onWiFiEvent(arduino_event_id_t event,arduino_event_info_t info){
  // Event callbacks run on another task. Only publish flags here; service and
  // socket changes stay on the application task, outside request/upload handling.
  if(event==ARDUINO_EVENT_WIFI_STA_DISCONNECTED){
    wifiLastDisconnectReason.store(info.wifi_sta_disconnected.reason);
    wifiDisconnectCount.fetch_add(1);networkServiceRefreshPending.store(true);
  }else if(event==ARDUINO_EVENT_WIFI_STA_GOT_IP||event==ARDUINO_EVENT_WIFI_STA_LOST_IP){
    networkServiceRefreshPending.store(true);
  }
}
// Recover the saved network after router downtime, including startup fallback AP mode.
static void logWiFiConnectionState(){
  static int8_t priorOnline=-1;
  const bool online=WiFi.status()==WL_CONNECTED;
  if(priorOnline!=(int8_t)online){
    priorOnline=online;
    AndersonDiagnostics::record(1,-1,online?WiFi.RSSI():(int32_t)wifiLastDisconnectReason.load(),online?"wifi-online":"wifi-offline");
  }
}
static void maintainWiFiConnection(){
  if(Update.isRunning()||otaAutoRebootPending)return;
  uint32_t now=millis();
  uint32_t currentIp=(uint32_t)WiFi.localIP();
  if(WiFi.status()==WL_CONNECTED&&currentIp!=0){
    wifiOfflineTimerStarted=false;
    if(setupAP&&WiFi.mode(WIFI_STA))setupAP=false;
    const bool refresh=networkServiceRefreshPending.exchange(false);
    if(!wifiWasConnected||refresh||currentIp!=lastStationIp){
      if(networkServerStarted){server.client().stop();server.stop();server.begin();++networkServiceRestarts;}
      configTzTime(store.get().tz.c_str(),"pool.ntp.org","time.nist.gov");
      MDNS.end();setupMdns();
    }
    lastStationIp=currentIp;wifiWasConnected=true;return;
  }
  wifiWasConnected=false;
  if(!store.get().ssid.length()){wifiOfflineTimerStarted=false;return;}
  if(!wifiOfflineTimerStarted){wifiOfflineTimerStarted=true;wifiOfflineSince=now;}
  if(WiFi.scanComplete()!=WIFI_SCAN_RUNNING&&(uint32_t)(now-lastWiFiRetry)>=WIFI_RETRY_INTERVAL_MS){
    lastWiFiRetry=now;WiFi.reconnect();
  }
  if((uint32_t)(now-wifiOfflineSince)>=WIFI_OFFLINE_REBOOT_MS){
    delay(40);ESP.restart();
  }
}
void setupRoutes(){
  const char* collectedHeaders[]={AUTH_HEADER,RECOVERY_PIN_HEADER,"X-Anderson-Update","X-Anderson-Lighting"};server.collectHeaders(collectedHeaders,4);
  server.on("/",HTTP_GET,[]{
    server.sendHeader("Cache-Control","no-store, no-cache, must-revalidate");
    if(bootFirmwareCheckPending||bootRecoveryMode){
      server.send(200,"text/html",R"BOOT(<!doctype html><html><meta name="viewport" content="width=device-width,initial-scale=1"><title>Anderson Home</title><style>body{background:#101c30;color:#eef4ff;font:16px system-ui;max-width:520px;margin:12vh auto;padding:24px}a{color:#adcaff}p{line-height:1.5}</style><h1>Anderson Home</h1><p id="message">Checking for a verified firmware update before loading the dashboard...</p><p><a href="/recovery">Firmware recovery</a></p><script>async function poll(){try{const controller=new AbortController(),timer=setTimeout(()=>controller.abort(),4000);let state;try{const response=await fetch('/api/boot-status',{cache:'no-store',signal:controller.signal});state=await response.json()}finally{clearTimeout(timer)}if(state.ready){location.reload();return}document.getElementById('message').textContent=state.recovery?'Recovery mode is active after repeated short boots. '+(state.message||'Waiting for a verified update.'):(state.message||'Checking for a verified firmware update...')}catch{}setTimeout(poll,1500)}poll();</script></html>)BOOT");return;
    }
    server.sendHeader("Content-Encoding","gzip");server.send_P(200,"text/html",(PGM_P)WEB_UI_GZ,WEB_UI_GZ_LEN);
  });
  // The boot owner is public status only, never a credential or a control.
  server.on("/api/lighting-system",HTTP_GET,[]{sendJson(newLighting()?"{\"active\":\"new\"}":"{\"active\":\"old\"}");});
  server.on("/api/lighting-system",HTTP_POST,[]{
    if(!requireUser())return;
    if(firmwareOperationBusy()){server.send(409,"text/plain","Firmware operation active");return;}
    JsonDocument d;if(!body(d))return;String mode=d["system"]|String("");
    if(mode!="old"&&mode!="new"){server.send(400,"text/plain","Choose Old or New Lighting");return;}
    LightingSystem next=mode=="new"?LightingSystem::New:LightingSystem::Old;
    if(next==lightingBootOwner()){sendJson("{\"ok\":true,\"rebooting\":false}");return;}
    // An authenticated, fully initialized mode switch is an intentional reboot,
    // not a failed startup. Verify the shared recovery counter is cleared first.
    if(!bleTxReady||!clearBootRecoveryAttempts()){server.send(503,"text/plain","Could not prepare a safe mode restart; current lighting remains active");return;}
    if(!saveNextLightingOwner(next)){server.send(507,"text/plain","Selection could not be saved; current lighting remains active");return;}
    // No power-off frame is sent. No new owner starts in this boot.
    // The reboot destroys old BLE connections, queued commands and workers.
    sendJson("{\"ok\":true,\"rebooting\":true}");delay(70);ESP.restart();
  });
  server.on("/api/boot-status",HTTP_GET,[]{
    JsonDocument state;deserializeJson(state,remoteUpdateStatusJson(ANDERSON_FIRMWARE_VERSION));
    JsonDocument out;out["ready"]=!bootFirmwareCheckPending&&!bootRecoveryMode;out["recovery"]=bootRecoveryMode;
    out["version"]=ANDERSON_FIRMWARE_VERSION;out["phase"]=state["phase"];out["message"]=state["message"];
    out["downloadedBytes"]=state["downloadedBytes"]|0U;out["bytes"]=state["bytes"]|0U;
    String json;serializeJson(out,json);sendJson(json);
  });
  server.on("/recovery",HTTP_GET,[]{server.sendHeader("Cache-Control","no-store, no-cache, must-revalidate");server.sendHeader("X-Content-Type-Options","nosniff");server.sendHeader("Content-Encoding","gzip");server.send_P(200,"text/html",(PGM_P)RECOVERY_UI_GZ,RECOVERY_UI_GZ_LEN);});
  server.on("/api/auth/status",HTTP_GET,[]{sendJson(pinAuthStatusJson());});
  server.on("/api/auth/unlock",HTTP_POST,[]{
    JsonDocument d;if(!body(d))return;String profile=d["profile"]|String("");profile.toLowerCase();String pin=d["pin"]|String("");uint8_t role=profileRole(profile);
    if(role==ROLE_NONE){server.send(400,"application/json","{\"ok\":false,\"error\":\"Choose Shirley or Jason\"}");return;}
    if(!pinProtectionEnabled){JsonDocument out;out["ok"]=true;out["pinEnabled"]=false;out["role"]=role==ROLE_ADMIN?"admin":"user";out["name"]=profileDisplayName(profile);String json;serializeJson(out,json);sendJson(json);return;}
    uint32_t retry=pinRetryAfter();if(retry){JsonDocument out;out["ok"]=false;out["error"]=String("Too many incorrect PIN attempts. Try again in ")+String(retry)+" seconds.";out["retryAfter"]=retry;String json;serializeJson(out,json);sendJson(json,429);return;}
    if(!verifyProfilePin(profile,pin,role)){notePinFailure();server.sendHeader("Cache-Control","no-store");server.send(401,"application/json","{\"ok\":false,\"error\":\"Incorrect four-digit PIN\"}");return;}
    clearPinFailures();JsonDocument out;out["ok"]=true;out["pinEnabled"]=true;out["token"]=issueAuthSession(role,profile);out["role"]=role==ROLE_ADMIN?"admin":"user";out["name"]=profileDisplayName(profile);out["expiresIn"]=AUTH_SESSION_TTL_MS/1000;String json;serializeJson(out,json);sendJson(json);
  });
  server.on("/api/auth/logout",HTTP_POST,[]{revokeAuthSession(server.header(AUTH_HEADER));server.sendHeader("Cache-Control","no-store");server.send(204);});
  server.on("/api/auth/config",HTTP_POST,[]{
    if(pinProtectionEnabled&&!requireAdmin())return;JsonDocument d;if(!body(d))return;bool enable=d["enabled"]|true;
    if(!enable){if(!allPinAuthConfigured()){server.send(409,"application/json","{\"ok\":false,\"error\":\"No profile PINs have been configured\"}");return;}if(!disablePinProtection()){server.send(500,"application/json","{\"ok\":false,\"error\":\"PIN protection could not be disabled\"}");return;}sendJson("{\"ok\":true,\"pinEnabled\":false}");return;}
    String shirleyPin=d["shirleyPin"]|String(""),jasonPin=d["jasonPin"]|String("");
    if(!fourDigitPin(shirleyPin)||!fourDigitPin(jasonPin)){server.send(400,"application/json","{\"ok\":false,\"error\":\"Both PINs must contain exactly four digits\"}");return;}
    if(shirleyPin==jasonPin){server.send(400,"application/json","{\"ok\":false,\"error\":\"Shirley and Jason must use different PINs\"}");return;}
    if(!configureProfilePins(shirleyPin,jasonPin)){server.send(500,"application/json","{\"ok\":false,\"error\":\"PINs could not be saved and verified\"}");return;}
    JsonDocument out;out["ok"]=true;out["pinEnabled"]=true;out["configured"]=true;out["token"]=issueAuthSession(ROLE_ADMIN,"jason");String json;serializeJson(out,json);sendJson(json);
  });
  server.on("/api/auth/pin",HTTP_POST,[]{
    if(!requireAdmin())return;JsonDocument d;if(!body(d))return;String profile=d["profile"]|String("");profile.toLowerCase();String pin=d["pin"]|String("");
    if(!allPinAuthConfigured()){server.send(409,"application/json","{\"ok\":false,\"error\":\"Configure both profile PINs before changing one individually\"}");return;}
    if(profileRole(profile)==ROLE_NONE){server.send(400,"application/json","{\"ok\":false,\"error\":\"Unknown profile\"}");return;}
    if(!fourDigitPin(pin)){server.send(400,"application/json","{\"ok\":false,\"error\":\"PIN must contain exactly four digits\"}");return;}
    if(pinMatchesExistingProfile(profile,pin)){server.send(400,"application/json","{\"ok\":false,\"error\":\"Each profile must use a different PIN\"}");return;}
    if(!updateSingleProfilePin(profile,pin)){server.send(500,"application/json","{\"ok\":false,\"error\":\"PIN could not be saved and verified\"}");return;}
    JsonDocument out;out["ok"]=true;out["pinEnabled"]=pinProtectionEnabled;out["configured"]=allPinAuthConfigured();if(profile=="jason")out["token"]=issueAuthSession(ROLE_ADMIN,"jason");String json;serializeJson(out,json);sendJson(json);
  });
  server.on("/api/login-preview",HTTP_GET,[]{if(!bootAllowsControls())return;sendJson(loginPreviewJson());});
  server.on("/api/state",HTTP_GET,[]{if(!requireUser())return;sendJson(stateJson());});
  server.on("/api/resume",HTTP_POST,[]{if(!requireUser())return;if(!timeValid()){sendJson("{\"ok\":false,\"error\":\"Waiting for time sync before resuming schedule\"}",503);return;}clearFavoriteOverride();manualOverride=false;manualOverrideUntil=0;tonightOptionOverride=false;tonightOptionUntil=0;tonightOptionId="";evaluateSchedule(true,"manual-resume");sendJson(stateJson());});

  server.on("/api/control",HTTP_POST,[]{
    if(!requireUser())return;JsonDocument d;if(!body(d))return;tonightOptionOverride=false;tonightOptionUntil=0;tonightOptionId="";manualOverride=true;manualOverrideUntil=timeValid()?nextPlannedScheduleChange(time(nullptr)):0;
    const bool sceneRequested=!d["name"].isNull()||!d["effect"].isNull()||d["colors"].is<JsonArray>();
    const bool favoriteRequested=(d["favoriteOverride"]|false)&&sceneRequested;
    const bool keepFavorite=favoriteRequested||(favoriteOverride&&!sceneRequested&&d["power"].isNull());
    if(!keepFavorite&&favoriteOverride)clearFavoriteOverride();
    if(keepFavorite){favoriteOverride=true;manualOverrideUntil=timeValid()?nextFavoritePowerBoundary(time(nullptr)):0;}
    const bool masterPowerCommand=!d["power"].isNull()&&!sceneRequested;
    if(masterPowerCommand)ble.setTarget(0);
    if(!d["power"].isNull())power=d["power"].as<bool>();else if(sceneRequested)power=true;
    if(!d["brightness"].isNull())brightness=constrain(d["brightness"].as<int>(),1,100);
    if(!d["speed"].isNull()){speedLevel=constrain(d["speed"].as<int>(),1,profileMaxSpeed());if(newLighting())runningTheme.nativeRate=0;}
    if(!d["name"].isNull())runningTheme.name=d["name"].as<String>();
    if(!d["effect"].isNull()){runningTheme.effect=profileEffectFromString(d["effect"].as<String>());runningTheme.nativeVariant=0;runningTheme.nativeDirection=1;runningTheme.nativeDensity=100;runningTheme.nativeRate=0;}
    if(newLighting()){if(!d["variant"].isNull())runningTheme.nativeVariant=constrain(d["variant"]|0,0,255);if(!d["direction"].isNull())runningTheme.nativeDirection=constrain(d["direction"]|1,1,6);if(!d["density"].isNull())runningTheme.nativeDensity=constrain(d["density"]|100,0,100);if(!d["nativeSpeed"].isNull())runningTheme.nativeRate=constrain(d["nativeSpeed"]|0,0,100);}
    if(d["colors"].is<JsonArray>()){JsonArray a=d["colors"].as<JsonArray>();runningTheme.colorCount=0;for(JsonVariant v:a){if(runningTheme.colorCount>=8)break;String s=v.as<String>();if(s.startsWith("#"))s.remove(0,1);runningTheme.colors[runningTheme.colorCount++]=strtoul(s.c_str(),nullptr,16);}if(runningTheme.colorCount==0){runningTheme.colors[0]=0xE08700;runningTheme.colorCount=1;}}
    // Restore a visible scene when manual ON (or a new effect) starts from the scheduler's dark Off placeholder.
    if(power&&!d["colors"].is<JsonArray>()&&(masterPowerCommand||sceneRequested)&&!themeHasVisibleColor(runningTheme)){
      const bool effectRequested=!d["effect"].isNull();const Effect chosenEffect=runningTheme.effect;
      runningTheme=restoredManualTheme();if(effectRequested)runningTheme.effect=chosenEffect;
    }
    if(favoriteOverride&&!saveFavoriteOverride()){clearFavoriteOverride();server.send(500,"text/plain","Favorite override storage failed");return;}
    applyRunning(true);
    recordSceneState("manual-control");
    const int8_t diagSlot=ble.getTarget()?((int8_t)ble.getTarget()-1):-1;
    AndersonDiagnostics::record(11,diagSlot,(power?1:0)|((int32_t)brightness<<8)|((int32_t)speedLevel<<16),runningTheme.name.c_str());
    if(sceneRequested)for(uint8_t i=0;i<runningTheme.colorCount&&i<8;i++)AndersonDiagnostics::record(11,diagSlot,(int32_t)(runningTheme.colors[i]&0xFFFFFFUL),"scene-rgb");
    sendJson(stateJson());
  });

  server.on("/api/native-effect",HTTP_POST,[]{
    if(!requireUser())return;if(!newLighting()){server.send(409,"text/plain","Native RGBIC effects require New Lighting");return;}
    JsonDocument d;if(!body(d))return;
    int mode=d["mode"]|0,variant=d["variant"]|0,direction=d["direction"]|1,density=d["density"]|100,rate=d["rate"]|5,br=d["brightness"]|brightness;
    JsonArray a=d["colors"].as<JsonArray>();
    if(!((mode>=1&&mode<=22)||mode==101||mode==102)||variant<0||variant>255||direction<1||direction>6||density<0||density>100||rate<1||rate>100||br<1||br>100||a.isNull()||!a.size()||a.size()>8){server.send(400,"text/plain","Invalid native effect settings");return;}
    Theme t;t.name=d["name"]|String(nativeEffectName(mode));if(t.name.length()>64)t.name=t.name.substring(0,64);t.effect=nativeEffect(mode);t.nativeVariant=variant;t.nativeDirection=direction;t.nativeDensity=density;t.nativeRate=rate;t.colorCount=0;
    for(JsonVariant v:a){String cs=v.as<String>();if(cs.startsWith("#"))cs.remove(0,1);if(cs.length()!=6){server.send(400,"text/plain","Invalid color");return;}char* end=nullptr;uint32_t c=strtoul(cs.c_str(),&end,16);if(!end||*end){server.send(400,"text/plain","Invalid color");return;}t.colors[t.colorCount++]=c;}
    clearFavoriteOverride();tonightOptionOverride=false;manualOverride=true;manualOverrideUntil=timeValid()?nextPlannedScheduleChange(time(nullptr)):0;runningTheme=t;power=true;brightness=br;const int rates[]={1,3,5,10,20,35,50,75};speedLevel=1;for(int i=1;i<8;i++)if(abs(rate-rates[i])<abs(rate-rates[speedLevel-1]))speedLevel=i+1;
    applyRunning(true);recordSceneState("native-effect");sendJson(stateJson());
  });
  server.on("/api/events",HTTP_GET,[]{
    if(!requireUser())return;int year=server.arg("year").toInt(),month=server.arg("month").toInt();if(year<2020)year=2026;if(year>2037){server.send(400,"text/plain","Built-in variable-date calendar is supported through 2037");return;}if(month<1||month>12)month=1;
    JsonDocument d;JsonArray arr=d["events"].to<JsonArray>();auto&s=store.get();int monthly=0;
    for(size_t i=0;i<EVENT_COUNT;i++){if(!eventAllowedInActiveSchedule(i)||!eventEffectiveOccursInMonth(i,year,month))continue;Theme et=effectiveEventTheme(i);JsonObject e=arr.add<JsonObject>();e["id"]=EVENTS[i].id;e["name"]=EVENTS[i].name;e["kind"]=kindName(EVENTS[i].kind);const auto& cat=eventCategoryDef(eventCategoryIndex(i));e["categoryId"]=cat.id;e["categoryName"]=cat.name;e["categoryColor"]=cat.color;e["when"]=eventEffectiveWhen(i,year);e["effect"]=effectName(et.effect);e["customized"]=i<MAX_BUILTIN_EVENTS?(eventOverrides[i].valid||eventOverrides[i].scheduleValid):false;e["speed"]=(i<MAX_BUILTIN_EVENTS&&eventOverrides[i].valid)?eventOverrides[i].speed:profileEventSpeed(i);e["enabled"]=eventStateEnabled(i);e["favorite"]=eventStateFavorite(i);JsonArray c=e["colors"].to<JsonArray>();for(int j=0;j<et.colorCount;j++)c.add(colorHex(et.colors[j]));addEventScheduleJson(e,i,year);addHolidayOptions(e,i);if(eventEffectiveUsesMonthTier(i)&&EVENTS[i].kind==EventKind::Awareness&&e["enabled"].as<bool>())monthly++;}
    d["overlap"]=monthly>1?String(monthly)+" month-long events enabled — overlap rule applies.":(monthly==1?"1 month-long event enabled.":"No month-long awareness themes enabled.");
    String out;serializeJson(d,out);sendJson(out);
  });
  server.on("/api/tonight-options",HTTP_GET,[]{
    if(!requireUser())return;if(!timeValid()){server.send(503,"application/json","{\"ok\":false,\"error\":\"Waiting for time sync\"}");return;}
    tm night{};if(!currentLightingNight(night)){server.send(503,"application/json","{\"ok\":false,\"error\":\"Tonight is unavailable\"}");return;}
    bool seen[MAX_BUILTIN_EVENTS];Theme custom;uint8_t cb=100,cs=1;String cid;size_t count=collectTonightOptions(night,seen,&custom,&cb,&cs,&cid);
    JsonDocument d;d["ok"]=true;char date[11];snprintf(date,sizeof(date),"%04d-%02d-%02d",night.tm_year+1900,night.tm_mon+1,night.tm_mday);d["night"]=date;d["selectedId"]=tonightOptionOverride?tonightOptionId:String("");
    JsonArray out=d["options"].to<JsonArray>();
    if(cid.length()){
      JsonObject o=out.add<JsonObject>();o["id"]=cid;o["name"]=custom.name;o["type"]="Custom event";o["effect"]=effectName(custom.effect);o["speed"]=cs;o["brightness"]=cb;
      JsonArray colors=o["colors"].to<JsonArray>();for(uint8_t c=0;c<custom.colorCount;c++)colors.add(colorHex(custom.colors[c]));
    }else for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++)if(seen[i]){
      Theme t=effectiveEventTheme(i);JsonObject o=out.add<JsonObject>();o["id"]=EVENTS[i].id;o["name"]=EVENTS[i].name;o["type"]=kindName(EVENTS[i].kind);o["effect"]=effectName(t.effect);
      o["speed"]=eventOverrides[i].valid?eventOverrides[i].speed:profileEventSpeed(i);o["brightness"]=100;JsonArray colors=o["colors"].to<JsonArray>();for(uint8_t c=0;c<t.colorCount;c++)colors.add(colorHex(t.colors[c]));
    }
    d["count"]=(uint32_t)count;String json;serializeJson(d,json);sendJson(json);
  });
  server.on("/api/tonight-options",HTTP_POST,[]{
    if(!requireUser())return;if(!timeValid()){server.send(503,"application/json","{\"ok\":false,\"error\":\"Waiting for time sync\"}");return;}
    JsonDocument request;if(!body(request))return;String id=request["id"]|String("");if(!id.length()){server.send(400,"application/json","{\"ok\":false,\"error\":\"Choose an event\"}");return;}
    tm night{};if(!currentLightingNight(night)){server.send(503,"application/json","{\"ok\":false,\"error\":\"Tonight is unavailable\"}");return;}
    Theme chosen;uint8_t br=100,sp=1;if(!tonightOptionById(night,id,chosen,br,sp)){server.send(409,"application/json","{\"ok\":false,\"error\":\"That event is not an eligible option for this lighting night\"}");return;}
    time_t now=time(nullptr);tm local{};localtime_r(&now,&local);auto& cfg=store.get();const bool s1=cfg.schedulerEnabled&&scheduler.inRunWindow(local),s2=cfg.schedule2Enabled&&scheduler.inSchedule2Window(local);if(s2&&!s1)br=cfg.schedule2Brightness;
    if(favoriteOverride)clearFavoriteOverride();
    tonightOptionUntil=nextPlannedScheduleChange(now);tonightOptionId=id;tonightOptionOverride=true;manualOverride=false;ble.setTarget(0);power=true;brightness=br;speedLevel=sp;runningTheme=chosen;applyRunning(true);recordSceneState("tonight-option");
    JsonDocument out;out["ok"]=true;out["id"]=id;out["name"]=chosen.name;out["effect"]=effectName(chosen.effect);out["speed"]=sp;out["brightness"]=br;out["until"]=(int64_t)tonightOptionUntil;JsonArray colors=out["colors"].to<JsonArray>();for(uint8_t c=0;c<chosen.colorCount;c++)colors.add(colorHex(chosen.colors[c]));String json;serializeJson(out,json);sendJson(json);
  });

  server.on("/api/event-categories",HTTP_GET,[]{
    if(!requireUser())return;JsonDocument d;d["mask"]=eventCategoryMask();d["expanded"]=activeEventColorTheme!=EventColorTheme::MajorUS&&activeEventColorTheme!=EventColorTheme::MajorExpanded;JsonArray arr=d["categories"].to<JsonArray>();
    for(uint8_t c=0;c<EVENT_CATEGORY_COUNT;c++){const auto& def=eventCategoryDef(c);JsonObject o=arr.add<JsonObject>();o["index"]=c;o["id"]=def.id;o["name"]=def.name;o["color"]=def.color;o["enabled"]=eventCategoryEnabled(c);uint16_t count=0;for(size_t i=0;i<EVENT_COUNT;i++)if(eventCategoryIndex(i)==c)count++;o["count"]=count;}
    String out;serializeJson(d,out);sendJson(out);
  });
  server.on("/api/event-categories",HTTP_POST,[]{
    if(!requireUser())return;JsonDocument d;if(!body(d))return;int index=d["index"]|-1;if(index<0||index>=EVENT_CATEGORY_COUNT||d["enabled"].isNull()){server.send(400,"application/json","{\"ok\":false,\"error\":\"Choose a valid event category and enabled state\"}");return;}bool enabled=d["enabled"].as<bool>();if(!eventCategorySetEnabled((uint8_t)index,enabled)){server.send(500,"application/json","{\"ok\":false,\"error\":\"Event category setting could not be saved\"}");return;}evaluateSchedule(true);const auto& def=eventCategoryDef((uint8_t)index);JsonDocument out;out["ok"]=true;out["index"]=index;out["id"]=def.id;out["name"]=def.name;out["color"]=def.color;out["enabled"]=eventCategoryEnabled((uint8_t)index);out["mask"]=eventCategoryMask();String json;serializeJson(out,json);sendJson(json);
  });

  server.on("/api/favorites",HTTP_GET,[]{
    if(!requireUser())return;JsonDocument d;JsonArray arr=d["events"].to<JsonArray>();bool added[MAX_BUILTIN_EVENTS]={false};
    auto appendFavorite=[&](size_t i,const char* label){if(i>=EVENT_COUNT||i>=MAX_BUILTIN_EVENTS)return;Theme et=effectiveEventTheme(i);JsonObject e=arr.add<JsonObject>();e["id"]=EVENTS[i].id;e["name"]=label?label:EVENTS[i].name;e["effect"]=effectName(et.effect);e["speed"]=eventOverrides[i].valid?eventOverrides[i].speed:profileEventSpeed(i);e["favorite"]=true;e["custom"]=false;JsonArray c=e["colors"].to<JsonArray>();for(int j=0;j<et.colorCount;j++)c.add(colorHex(et.colors[j]));added[i]=true;};
    for(const auto& fav:MASTER_SCENE_FAVORITES){int idx=eventIndexById(fav.id);if(idx>=0&&eventStateFavorite((size_t)idx))appendFavorite((size_t)idx,fav.label);}
    for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++)if(eventStateFavorite(i)&&!added[i])appendFavorite(i,EVENTS[i].name);
    JsonDocument presets;if(!deserializeJson(presets,presetStoreRaw())&&presets.is<JsonArray>())for(JsonObject p:presets.as<JsonArray>()){if(!(p["favorite"]|false))continue;JsonObject e=arr.add<JsonObject>();e["id"]=p["id"];e["name"]=p["name"];e["effect"]=effectName(profileEffectFromString(p["effect"]|String("Jump")));e["brightness"]=constrain(p["brightness"]|100,1,100);e["speed"]=constrain(p["speed"]|1,1,profileMaxSpeed());e["enabled"]=p["enabled"]|true;e["custom"]=true;JsonArray c=e["colors"].to<JsonArray>();for(JsonVariant v:p["colors"].as<JsonArray>())c.add(v.as<String>());}
    String out;serializeJson(d,out);sendJson(out);
  });
  server.on("/api/events/search",HTTP_GET,[]{if(!requireUser())return;int year=server.arg("year").toInt();String query=server.arg("q");query.trim();query.toLowerCase();if(year<2020||year>2037||!query.length()){server.send(400,"text/plain","Choose a supported year and search term");return;}JsonDocument d;JsonArray arr=d["events"].to<JsonArray>();bool truncated=false;for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++){if(!eventAllowedInActiveSchedule(i))continue;String when=eventEffectiveWhen(i,year);if(when.startsWith("No scheduled"))continue;String hay=String(EVENTS[i].name)+" "+when+" "+kindName(EVENTS[i].kind)+" "+eventCategoryDef(eventCategoryIndex(i)).name;hay.toLowerCase();if(hay.indexOf(query)<0)continue;if(arr.size()>=96){truncated=true;break;}Theme et=effectiveEventTheme(i);JsonObject e=arr.add<JsonObject>();e["id"]=EVENTS[i].id;e["name"]=EVENTS[i].name;e["when"]=when;e["kind"]=kindName(EVENTS[i].kind);const auto& cat=eventCategoryDef(eventCategoryIndex(i));e["categoryId"]=cat.id;e["categoryName"]=cat.name;e["categoryColor"]=cat.color;e["effect"]=effectName(et.effect);e["speed"]=eventOverrides[i].valid?eventOverrides[i].speed:profileEventSpeed(i);e["enabled"]=eventStateEnabled(i);e["favorite"]=eventStateFavorite(i);e["customized"]=eventOverrides[i].valid||eventOverrides[i].scheduleValid;addEventScheduleJson(e,i,year);addHolidayOptions(e,i);JsonArray c=e["colors"].to<JsonArray>();for(uint8_t k=0;k<et.colorCount;k++)c.add(colorHex(et.colors[k]));}d["truncated"]=truncated;String out;serializeJson(d,out);sendJson(out);});
  server.on("/api/event",HTTP_POST,[]{
    if(!requireUser())return;JsonDocument d;if(!body(d))return;String id=d["id"].as<String>();int i=eventIndexById(id);if(i<0||i>=(int)EVENT_COUNT||i>=(int)MAX_BUILTIN_EVENTS){server.send(404,"text/plain","Unknown event");return;}
    if(!d["enabled"].isNull()&&!eventStateSetEnabled(i,d["enabled"].as<bool>())){
      server.send(500,"text/plain","Event enabled preference write failed");return;
    }
    if(!d["favorite"].isNull()&&!eventStateSetFavorite(i,d["favorite"].as<bool>())){
      server.send(500,"text/plain","Event favorite preference write failed");return;
    }
    if(d["reset"]|false){if(!clearEventOverride(i)){server.send(500,"text/plain","Event override reset failed");return;}}
    else{
      if(!d["effect"].isNull()||!d["speed"].isNull()||d["colors"].is<JsonArray>()||(newLighting()&&!d["colorOption"].isNull())){int option=-1;Theme et=effectiveEventTheme(i);uint8_t esp=eventOverrides[i].valid?eventOverrides[i].speed:profileEventSpeed(i);if(!d["effect"].isNull())et.effect=profileEffectFromString(d["effect"].as<String>());if(!d["speed"].isNull())esp=constrain(d["speed"].as<int>(),1,profileMaxSpeed(2));if(d["colors"].is<JsonArray>()){et.colorCount=0;for(JsonVariant v:d["colors"].as<JsonArray>()){if(et.colorCount>=8)break;String cs=v.as<String>();if(cs.startsWith("#"))cs.remove(0,1);if(cs.length()==6)et.colors[et.colorCount++]=strtoul(cs.c_str(),nullptr,16);}if(!et.colorCount){server.send(400,"text/plain","Event must contain at least one valid color");return;}}if(newLighting()){if(!d["colorOption"].isNull()){option=d["colorOption"]|0;if(option<1||option>255||!applyHolidayOption(i,(uint8_t)option,et)){server.send(400,"text/plain","Invalid holiday palette");return;}}else if(d["colors"].is<JsonArray>())option=0;}if(!saveEventOverride(i,et,esp,option)){server.send(500,"text/plain","Event override write failed");return;}}
      if(d["resetSchedule"]|false){if(!clearEventScheduleOverride(i)){server.send(500,"text/plain","Event schedule reset failed");return;}}
      else if(d["schedule"].is<JsonObject>()){JsonObject sc=d["schedule"].as<JsonObject>();String modeName=sc["mode"]|String("default");uint8_t mode=modeName=="date"?1:(modeName=="range"?2:(modeName=="month"?3:0));bool annual=sc["annual"]|true;int requestedYear=sc["year"]|0;uint16_t sy=annual?0:(uint16_t)constrain(requestedYear,2020,2037);uint8_t sm=constrain(sc["startMonth"]|1,1,12),sd=constrain(sc["startDay"]|1,1,31),em=constrain(sc["endMonth"]|sm,1,12),ed=constrain(sc["endDay"]|sd,1,31);if(mode==1){em=sm;ed=sd;}if(mode==3){sd=1;em=sm;ed=eventDaysInMonth(sy?sy:2028,sm);}bool customTime=sc["customTime"]|false;String startText=sc["start"]|String("00:00"),endText=sc["end"]|String("00:00");auto validClock=[](const String& value){if(value.length()!=5||value[2]!=':')return false;for(int k:{0,1,3,4})if(value[k]<'0'||value[k]>'9')return false;int h=value.substring(0,2).toInt(),m=value.substring(3).toInt();return h>=0&&h<24&&m>=0&&m<60;};if(customTime&&(!validClock(startText)||!validClock(endText))){server.send(400,"text/plain","Choose valid event start and end times");return;}uint16_t startMinutes=parseTime(startText,0),endMinutes=parseTime(endText,0);if(mode==0&&!customTime){if(!clearEventScheduleOverride(i)){server.send(500,"text/plain","Event schedule reset failed");return;}}else if(!saveEventScheduleOverride(i,mode,sy,sm,sd,em,ed,customTime,startMinutes,endMinutes)){server.send(400,"text/plain","Event schedule could not be saved. Check the selected dates.");return;}}
    }
    evaluateSchedule(true,"configuration");sendJson(stateJson());
  });

  server.on("/api/backup/status",HTTP_GET,[]{if(!requireAdmin())return;sendJson(settingsBackupStatusJson());});
  server.on("/api/backup/settings",HTTP_POST,[]{if(!requireAdmin())return;JsonDocument d;if(!body(d))return;int raw=d["mask"]|SETTINGS_BACKUP_DEFAULT_MASK;if(raw<0||raw>SETTINGS_BACKUP_DEFAULT_MASK){server.send(400,"application/json","{\"ok\":false,\"error\":\"Invalid backup selection\"}");return;}if(!settingsBackupSetMask((uint8_t)raw)){server.send(500,"application/json","{\"ok\":false,\"error\":\"Backup selection could not be saved\"}");return;}sendJson(settingsBackupStatusJson());});
  server.on("/api/backup/manual",HTTP_POST,[]{if(!requireAdmin())return;JsonDocument d;if(server.arg("plain").length()&&!body(d))return;if(!d["mask"].isNull()&&!settingsBackupSetMask((uint8_t)constrain(d["mask"].as<int>(),0,(int)SETTINGS_BACKUP_DEFAULT_MASK))){server.send(500,"application/json","{\"ok\":false,\"error\":\"Backup selection could not be saved\"}");return;}if(!createSettingsBackup(false)){server.send(500,"application/json","{\"ok\":false,\"error\":\"Manual backup failed\"}");return;}sendJson(settingsBackupStatusJson());});
  server.on("/api/backup/restore",HTTP_POST,[]{if(!requireAdmin())return;if(firmwareOperationBusy()){server.send(409,"application/json","{\"ok\":false,\"error\":\"A firmware operation is already active\"}");return;}if(!restoreSettingsBackup()){server.send(500,"application/json","{\"ok\":false,\"error\":\"Backup restore failed or no backup is available\"}");return;}sendJson("{\"ok\":true,\"rebooting\":true}");delay(350);ESP.restart();});

  server.on("/api/settings",HTTP_POST,[]{
    if(!requireUser())return;uint8_t role=requestRole();JsonDocument d;if(!body(d))return;bool adminChange=!d["overlap"].isNull()||!d["on"].isNull()||!d["off"].isNull()||!d["lead"].isNull()||!d["trail"].isNull()||!d["tz"].isNull()||!d["schedule1Dusk"].isNull()||!d["schedule2End"].isNull()||!d["schedule2Dawn"].isNull()||!d["schedule2Brightness"].isNull();if(role<ROLE_ADMIN&&adminChange){server.send(403,"application/json","{\"ok\":false,\"error\":\"Only Jason can change controller settings\"}");return;}AppSettings next=store.get();
    if(!d["overlap"].isNull()){String v=d["overlap"].as<String>();next.overlap=v=="split"?1:(v=="combine"?2:0);}if(!d["on"].isNull())next.onMinutes=parseTime(d["on"].as<String>(),next.onMinutes);if(!d["off"].isNull())next.offMinutes=parseTime(d["off"].as<String>(),next.offMinutes);if(!d["lead"].isNull())next.leadDays=constrain(d["lead"].as<int>(),0,14);if(!d["trail"].isNull())next.trailDays=constrain(d["trail"].as<int>(),0,7);if(!d["tz"].isNull())next.tz=d["tz"].as<String>();if(!d["scheduler"].isNull())next.schedulerEnabled=d["scheduler"].as<bool>();if(!d["scheduler2"].isNull())next.schedule2Enabled=d["scheduler2"].as<bool>();if(!d["schedule1Dusk"].isNull())next.schedule1StartAtDusk=d["schedule1Dusk"].as<bool>();if(!d["schedule2End"].isNull())next.schedule2EndMinutes=parseTime(d["schedule2End"].as<String>(),next.schedule2EndMinutes);if(!d["schedule2Dawn"].isNull())next.schedule2EndAtDawn=d["schedule2Dawn"].as<bool>();if(!d["schedule2Brightness"].isNull())next.schedule2Brightness=constrain(d["schedule2Brightness"].as<int>(),1,100);
    if(!store.saveSettings(next)){server.send(500,"application/json","{\"ok\":false,\"error\":\"Schedule settings write failed; previous settings were retained\"}");return;}if(!d["tz"].isNull())configTzTime(store.get().tz.c_str(),"pool.ntp.org","time.nist.gov");evaluateSchedule(true,"configuration");sendJson(stateJson());
  });

  server.on("/api/event-color-theme",HTTP_GET,[]{if(!requireUser())return;JsonDocument d;d["theme"]=eventColorThemeId(activeEventColorTheme);d["name"]=eventColorThemeName(activeEventColorTheme);d["generation"]=eventColorThemeGeneration;String out;serializeJson(d,out);sendJson(out);});
  server.on("/api/event-color-theme",HTTP_POST,[]{if(!requireUser())return;JsonDocument d;if(!body(d))return;String id=d["theme"]|String("");EventColorTheme next=newLighting()&&id=="major16"?EventColorTheme::MajorExpanded:id=="1"?EventColorTheme::MajorUS:(id=="3.0.28"?EventColorTheme::V3028:(id=="3.0.29"?EventColorTheme::V3029:activeEventColorTheme));if(id!="1"&&id!="3.0.28"&&id!="3.0.29"&&!(newLighting()&&id=="major16")){server.send(400,"application/json","{\"ok\":false,\"error\":\"Choose Major U.S., 9-color expanded, or 16-color expanded holidays\"}");return;}if(!setEventColorTheme(next)){server.send(500,"application/json","{\"ok\":false,\"error\":\"Event color scheme write failed\"}");return;}evaluateSchedule(true);JsonDocument out;out["ok"]=true;out["theme"]=eventColorThemeId(activeEventColorTheme);out["name"]=eventColorThemeName(activeEventColorTheme);out["generation"]=eventColorThemeGeneration;String json;serializeJson(out,json);sendJson(json);});

  server.on("/api/colors",HTTP_GET,[]{if(!requireUser())return;JsonDocument d;d["locked"]=false;d["overwriteOnly"]=true;d["theme"]=eventColorThemeId(activeEventColorTheme);size_t count=eventColorPresetCount(activeEventColorTheme);JsonArray colors=d["colors"].to<JsonArray>();JsonArray presets=d["presets"].to<JsonArray>();for(size_t i=0;i<count;i++){uint32_t c=eventColorPresetValue(i);colors.add(colorHex(c));JsonObject p=presets.add<JsonObject>();p["index"]=(uint32_t)i;p["name"]=eventColorPresetName(i);p["color"]=colorHex(c);p["default"]=colorHex(eventColorPresetDefault(i));p["customized"]=c!=eventColorPresetDefault(i);}String json;serializeJson(d,json);sendJson(json);});
  server.on("/api/colors",HTTP_POST,[]{if(!requireAdmin())return;JsonDocument d;if(!body(d))return;if(d["index"].isNull()||d["color"].isNull()){server.send(400,"application/json","{\"ok\":false,\"error\":\"Select an existing preset and color\"}");return;}int index=d["index"].as<int>();size_t count=eventColorPresetCount(activeEventColorTheme);if(index<0||(size_t)index>=count){server.send(400,"application/json","{\"ok\":false,\"error\":\"That preset is not available in the selected event scheme\"}");return;}String s=d["color"].as<String>();s.trim();if(s.startsWith("#"))s.remove(0,1);if(s.length()!=6){server.send(400,"application/json","{\"ok\":false,\"error\":\"Use a six-digit HEX color\"}");return;}for(char c:s)if(!isxdigit((unsigned char)c)){server.send(400,"application/json","{\"ok\":false,\"error\":\"Use a valid HEX color\"}");return;}uint32_t color=strtoul(s.c_str(),nullptr,16)&0xFFFFFF;if(!saveEventColorPreset((size_t)index,color)){server.send(500,"application/json","{\"ok\":false,\"error\":\"Preset overwrite failed verification\"}");return;}evaluateSchedule(true);JsonDocument out;out["ok"]=true;out["index"]=index;out["name"]=eventColorPresetName(index);out["color"]=colorHex(eventColorPresetValue(index));String json;serializeJson(out,json);sendJson(json);});


  // ANDERSON_HOME_CUSTOM_LIGHTS: all profiles may preview and change Enabled/Favorite; only Jason may create or delete.
  server.on("/api/presets",HTTP_GET,[]{
    if(!requireUser())return;if(!customFsReady){server.send(500,"text/plain","Persistent storage unavailable");return;}String raw=presetStoreRaw();JsonDocument check;if(deserializeJson(check,raw)||!check.is<JsonArray>())raw="[]";else{for(JsonObject o:check.as<JsonArray>())o["effect"]=effectName(profileEffectFromString(o["effect"]|String("Jump")));raw="";serializeJson(check,raw);}String json;json.reserve(raw.length()+20);json="{\"presets\":";json+=raw;json+="}";sendJson(json);
  });
  server.on("/api/preset",HTTP_POST,[]{
    if(!requireUser())return;uint8_t role=requestRole();if(!customFsReady){server.send(500,"text/plain","Persistent storage unavailable");return;}JsonDocument d;if(!body(d))return;String id=d["id"] | "";String deleteId=d["deleteId"] | "";String name=d["name"] | "";name.trim();String raw=presetStoreRaw();JsonDocument list;if(deserializeJson(list,raw)||!list.is<JsonArray>())list.to<JsonArray>();JsonArray arr=list.as<JsonArray>();bool preferenceUpdate=id.length()&&!deleteId.length()&&!name.length()&&(!d["enabled"].isNull()||!d["favorite"].isNull());
    if(preferenceUpdate){bool found=false;bool enabled=true,favorite=false;for(JsonObject o:arr)if(o["id"].as<String>()==id){if(!d["enabled"].isNull())o["enabled"]=d["enabled"].as<bool>();if(!d["favorite"].isNull())o["favorite"]=d["favorite"].as<bool>();enabled=o["enabled"]|true;favorite=o["favorite"]|false;found=true;break;}if(!found){server.send(404,"text/plain","Custom light not found");return;}String out;serializeJson(list,out);if(out.length()>3800){server.send(507,"text/plain","Custom-light storage is full");return;}if(!customFileWrite("/custom_lights.json",out)){server.send(500,"text/plain","Custom light preference write failed");return;}JsonDocument ack;ack["ok"]=true;ack["id"]=id;ack["enabled"]=enabled;ack["favorite"]=favorite;String json;serializeJson(ack,json);sendJson(json);customScheduleRefreshPending=true;customScheduleRefreshAt=millis()+350;return;}
    if(role<ROLE_ADMIN){server.send(403,"application/json","{\"ok\":false,\"error\":\"Only Jason can create or delete custom lights\"}");return;}
    if(deleteId.length()){String oldPresets=raw,oldSchedules=scheduleStoreRaw();JsonDocument sched;if(deserializeJson(sched,oldSchedules)||!sched.is<JsonArray>())sched.to<JsonArray>();JsonArray sa=sched.as<JsonArray>();bool found=false;for(int i=(int)arr.size()-1;i>=0;i--)if(arr[i]["id"].as<String>()==deleteId){arr.remove(i);found=true;}if(!found){server.send(404,"text/plain","Custom light not found");return;}for(int i=(int)sa.size()-1;i>=0;i--)if(sa[i]["presetId"].as<String>()==deleteId)sa.remove(i);String newPresets,newSchedules;serializeJson(list,newPresets);serializeJson(sched,newSchedules);if(!customFileWrite("/custom_schedules.json",newSchedules)){server.send(500,"text/plain","Dependent schedule update failed; custom light was not deleted");return;}if(!customFileWrite("/custom_lights.json",newPresets)){bool rolledBack=customFileWrite("/custom_schedules.json",oldSchedules);server.send(500,"text/plain",rolledBack?"Custom light delete failed; previous schedules were restored":"Custom light delete failed and schedule rollback needs review");return;}sendJson("{\"ok\":true}");customScheduleRefreshPending=true;customScheduleRefreshAt=millis()+350;return;}
    if(!name.length()){server.send(400,"text/plain","Give this custom light a name");return;}for(JsonObject x:arr){String n=x["name"].as<String>();if(n.equalsIgnoreCase(name)){server.send(409,"text/plain","That custom light name is already in use");return;}}
    if(arr.size()>=12){server.send(409,"text/plain","Custom-light capacity reached (12). Delete one before adding another.");return;}uint32_t seq=nextStoredId(arr,'p');if(!seq){server.send(500,"text/plain","Could not reserve a stable custom-light ID");return;}String newId=String("p")+String(seq);JsonObject o=arr.add<JsonObject>();o["id"]=newId;o["name"]=name;o["effect"]=effectName(profileEffectFromString(d["effect"]|String("Jump")));o["brightness"]=constrain(d["brightness"]|100,1,100);o["speed"]=constrain(d["speed"]|1,1,profileMaxSpeed());if(newLighting()){o["variant"]=constrain(d["variant"]|0,0,255);o["direction"]=constrain(d["direction"]|1,1,6);o["density"]=constrain(d["density"]|100,0,100);o["nativeSpeed"]=constrain(d["nativeSpeed"]|0,0,100);}o["enabled"]=true;o["favorite"]=false;JsonArray c=o["colors"].to<JsonArray>();if(d["colors"].is<JsonArray>())for(JsonVariant v:d["colors"].as<JsonArray>()){if(c.size()>=8)break;String color=v.as<String>();if(color.length())c.add(newLighting()?color:andersonCorrectHex(color));}if(!c.size())c.add("#FFFF44");
    String out;serializeJson(list,out);if(out.length()>3800){server.send(507,"text/plain","Custom-light storage is full");return;}if(!customFileWrite("/custom_lights.json",out)){server.send(500,"text/plain","Custom light file write failed");return;}JsonDocument r;r["ok"]=true;r["id"]=newId;r["count"]=(uint32_t)arr.size();r["fileBytes"]=(uint32_t)presetStoreRaw().length();r["backend"]="NVS";String json;serializeJson(r,json);sendJson(json);
  });
  server.on("/api/custom-schedules",HTTP_GET,[]{
    if(!requireUser())return;if(!customFsReady){server.send(500,"text/plain","Persistent storage unavailable");return;}int year=server.arg("year").toInt(),month=server.arg("month").toInt();String raw=scheduleStoreRaw();JsonDocument list,presets;if(deserializeJson(list,raw)||!list.is<JsonArray>())list.to<JsonArray>();if(deserializeJson(presets,presetStoreRaw())||!presets.is<JsonArray>())presets.to<JsonArray>();JsonDocument d;JsonArray out=d["items"].to<JsonArray>();for(JsonObject o:list.as<JsonArray>()){bool annual=o["annual"]|true;int oy=o["year"]|0,om=o["month"]|0;if(month>=1&&month<=12&&om!=month)continue;if(!annual&&year>=2020&&oy!=year)continue;JsonObject z=out.add<JsonObject>();z["id"]=o["id"];z["presetId"]=o["presetId"];z["year"]=oy;z["month"]=om;z["day"]=o["day"]|0;z["annual"]=annual;z["enabled"]=o["enabled"]|true;Theme t;uint8_t br=100,sp=1;String n;if(loadPresetThemeFromArray(presets.as<JsonArray>(),o["presetId"].as<String>(),t,br,sp,&n)){z["name"]=n;z["effect"]=effectName(t.effect);z["brightness"]=br;z["speed"]=sp;JsonArray c=z["colors"].to<JsonArray>();for(uint8_t i=0;i<t.colorCount;i++)c.add(colorHex(t.colors[i]));}}String json;serializeJson(d,json);sendJson(json);
  });
  server.on("/api/custom-schedules",HTTP_POST,[]{
    if(!requireUser())return;uint8_t role=requestRole();if(!customFsReady){server.send(500,"text/plain","Persistent storage unavailable");return;}JsonDocument d;if(!body(d))return;String id=d["id"].as<String>();String savedId=id;bool removing=(d["remove"]|false)&&id.length();bool toggling=id.length()&&!d["enabled"].isNull();String presetId=d["presetId"].as<String>();
    if(!removing&&!toggling){if(role<ROLE_ADMIN){server.send(403,"application/json","{\"ok\":false,\"error\":\"Only Jason can create custom schedules\"}");return;}Theme t;uint8_t br=100,sp=1;if(!loadPresetTheme(presetId,t,br,sp)){server.send(404,"text/plain","Custom light not found");return;}int month=d["month"]|0,day=d["day"]|0,year=d["year"]|0;if(month<1||month>12||day<1||day>31){server.send(400,"text/plain","Choose a valid schedule date");return;}}
    String raw=scheduleStoreRaw();JsonDocument list;if(deserializeJson(list,raw)||!list.is<JsonArray>())list.to<JsonArray>();JsonArray arr=list.as<JsonArray>();if(removing){for(int i=(int)arr.size()-1;i>=0;i--)if(arr[i]["id"].as<String>()==id)arr.remove(i);}else if(toggling){bool found=false;for(JsonObject o:arr)if(o["id"].as<String>()==id){o["enabled"]=d["enabled"].as<bool>();found=true;break;}if(!found){server.send(404,"text/plain","Schedule entry not found");return;}}else{if(arr.size()>=32){server.send(409,"text/plain","Schedule capacity reached (32). Delete one before adding another.");return;}int month=d["month"]|0,day=d["day"]|0,year=d["year"]|0;uint32_t seq=nextStoredId(arr,'s');if(!seq){server.send(500,"text/plain","Could not reserve a stable schedule ID");return;}savedId=String("s")+String(seq);JsonObject o=arr.add<JsonObject>();o["id"]=savedId;o["presetId"]=presetId;o["month"]=month;o["day"]=day;o["year"]=year;o["annual"]=d["annual"]|true;o["enabled"]=true;}
    String out;serializeJson(list,out);if(out.length()>3800){server.send(507,"text/plain","Schedule storage is full");return;}if(!customFileWrite("/custom_schedules.json",out)){server.send(500,"text/plain","Schedule file write failed");return;}JsonDocument ack;ack["ok"]=true;ack["id"]=savedId;ack["count"]=(uint32_t)arr.size();ack["fileBytes"]=(uint32_t)scheduleStoreRaw().length();ack["backend"]="NVS";String ackJson;serializeJson(ack,ackJson);sendJson(ackJson);customScheduleRefreshPending=true;customScheduleRefreshAt=millis()+350;
  });
  server.on("/api/system",HTTP_GET,[]{if(!requireAdmin())return;sendJson(systemJson());});

  server.on("/api/transmit-power",HTTP_GET,[]{
    if(!requireAdmin())return;sendJson(radioTxJson());
  });
  server.on("/api/transmit-power",HTTP_POST,[]{
    if(!requireAdmin())return;
    if(firmwareOperationBusy()){server.send(409,"application/json","{\"ok\":false,\"error\":\"Firmware operation in progress\"}");return;}
    JsonDocument d;if(!body(d))return;
    if(!d["wifiIndex"].is<int>()||!d["bleDbm"].is<int>()){server.send(400,"application/json","{\"ok\":false,\"error\":\"Both power levels must be integers\"}");return;}
    int wantedWifi=d["wifiIndex"].as<int>(),wantedBle=d["bleDbm"].as<int>();
    if(wantedWifi<0||wantedWifi>=(int)(sizeof(WIFI_TX_VALUES)/sizeof(WIFI_TX_VALUES[0]))||!supportedBleTx(wantedBle)){
      server.send(400,"application/json","{\"ok\":false,\"error\":\"Unsupported transmit power level\"}");return;
    }
    uint8_t oldWifi=wifiTxIndex;int8_t oldBle=bleTxDbm;
    if(!WiFi.setTxPower(WIFI_TX_VALUES[wantedWifi])){server.send(500,"application/json","{\"ok\":false,\"error\":\"Wi-Fi radio rejected the requested level\"}");return;}
#ifndef MOCK_BLE
    if(bleTxReady&&!NimBLEDevice::setPower((int8_t)wantedBle)){
      WiFi.setTxPower(WIFI_TX_VALUES[oldWifi]);
      server.send(500,"application/json","{\"ok\":false,\"error\":\"Bluetooth radio rejected the requested level\"}");return;
    }
#endif
    LightingPreferences p;bool saved=false;
    if(p.begin("anderson-tx",false)){
      p.putUChar("wifi",(uint8_t)wantedWifi);p.putChar("ble",(int8_t)wantedBle);
      saved=p.getUChar("wifi",255)==wantedWifi&&p.getChar("ble",127)==wantedBle;p.end();
    }
    if(!saved){
      WiFi.setTxPower(WIFI_TX_VALUES[oldWifi]);
#ifndef MOCK_BLE
      if(bleTxReady)NimBLEDevice::setPower(oldBle);
#endif
      server.send(500,"application/json","{\"ok\":false,\"error\":\"Could not verify persistent radio settings\"}");return;
    }
    wifiTxIndex=(uint8_t)wantedWifi;bleTxDbm=(int8_t)wantedBle;
    sendJson(radioTxJson());
  });


  server.on("/api/palette-migration",HTTP_GET,[]{if(!requireAdmin())return;if(newLighting()){server.send(409,"text/plain","Legacy migration applies only to Old Lighting");return;}sendJson(paletteColorMigrationStatusJson());});
  server.on("/api/palette-migration",HTTP_POST,[]{
    if(!requireAdmin())return;if(newLighting()){server.send(409,"text/plain","Legacy migration applies only to Old Lighting");return;}if(firmwareOperationBusy()){server.send(409,"application/json","{\"ok\":false,\"error\":\"A firmware operation is already active\"}");return;}JsonDocument d;if(!body(d))return;String action=d["action"]|String("");bool ok=false;if(action=="restore")ok=restoreOriginalPaletteColors();else if(action=="apply")ok=reapplyCorrectedPaletteColors();else{server.send(400,"application/json","{\"ok\":false,\"error\":\"Use action restore or apply\"}");return;}if(!ok){server.send(500,"application/json","{\"ok\":false,\"error\":\"Palette migration operation failed verification\"}");return;}sendJson(paletteColorMigrationStatusJson());delay(250);ESP.restart();
  });

  // Profile-screen shortcut: only the fixed, signed, forward-only OTA channel.
  // No credentials, firmware URL, raw upload, rollback, or hold-reset inputs are accepted.
  auto publicUpdateStatus=[](){
    JsonDocument state;deserializeJson(state,remoteUpdateStatusJson(ANDERSON_FIRMWARE_VERSION));
    JsonDocument out;out["currentVersion"]=ANDERSON_FIRMWARE_VERSION;out["runningCommit"]=ANDERSON_BUILD_COMMIT;
    out["operationId"]=state["operationId"];out["operationComplete"]=state["operationComplete"];out["ok"]=state["ok"];
    out["signatureValid"]=state["signatureValid"];out["installReady"]=state["installReady"];out["operationBusy"]=state["operationBusy"];
    out["availableVersion"]=state["availableVersion"];out["availableCommit"]=state["commit"];
    out["phase"]=state["phase"];out["message"]=state["message"];out["bytes"]=state["bytes"];out["downloadedBytes"]=state["downloadedBytes"];
    String json;serializeJson(out,json);sendJson(json);
  };
  server.on("/api/public/remote-update",HTTP_GET,publicUpdateStatus);
  server.on("/api/public/remote-update",HTTP_POST,[publicUpdateStatus](){
    if(server.header("X-Anderson-Update")!="signed"){sendJson(R"JSON({"ok":false,"message":"Use the Remote Update button on Anderson Home"})JSON",403);return;}
    if(firmwareOperationBusy()){
      if(remoteUpdateOperationBusy()){publicUpdateStatus();return;}
      sendJson(R"JSON({"ok":false,"message":"Another firmware operation is active."})JSON",409);return;
    }
    static bool requested=false;static uint32_t lastRequest=0;
    const uint32_t now=millis();
    if(requested&&(uint32_t)(now-lastRequest)<30000UL){sendJson(R"JSON({"ok":false,"message":"Please wait 30 seconds before checking again."})JSON",429);return;}
    requested=true;lastRequest=now;
    remoteUpdateInstallJson(ANDERSON_FIRMWARE_VERSION);publicUpdateStatus();
  });
  server.on("/api/remote-update",HTTP_GET,[]{if(!requireAdmin())return;sendJson(remoteUpdateStatusJson(ANDERSON_FIRMWARE_VERSION));});
  server.on("/api/remote-update/check",HTTP_POST,[]{if(!requireAdmin())return;sendJson(remoteUpdateCheckJson(ANDERSON_FIRMWARE_VERSION));});
  server.on("/api/remote-update/install",HTTP_POST,[]{if(!requireAdmin())return;sendJson(remoteUpdateInstallJson(ANDERSON_FIRMWARE_VERSION));});
  server.on("/api/remote-update/resume",HTTP_POST,[]{if(!requireAdmin())return;sendJson(remoteUpdateResumeJson(ANDERSON_FIRMWARE_VERSION));});

  server.on("/api/firmware",HTTP_GET,[]{sendJson(firmwareJson());});
  // ANDERSON_PROTECTED_OTA: routine uploads require Jason's session; independent recovery verifies Jason's PIN directly.
  server.on("/api/update",HTTP_POST,[]{
    if(!otaUploadAllowed){server.sendHeader("Cache-Control","no-store");server.send(otaUploadResponseCode,"text/plain",otaUploadError.length()?otaUploadError:"Firmware upload was not accepted");return;}
    if(!otaUploadOk){server.send(500,"text/plain",otaUploadError.length()?otaUploadError:"Firmware update failed");return;}
    if(otaRecoveryRequest&&pinProtectionEnabled&&!disablePinProtection()){server.send(500,"text/plain","Firmware was verified, but PIN recovery could not be saved. Retry recovery before rebooting.");return;}if(otaRecoveryRequest)clearBootRecoveryAttempts();JsonDocument d;d["ok"]=true;d["recovery"]=otaRecoveryRequest;d["pinEnabled"]=pinProtectionEnabled;d["message"]=otaRecoveryRequest?"Firmware verified and PIN protection disabled. NanoC6 will reboot automatically.":"Firmware verified. NanoC6 will reboot automatically into the new firmware.";String out;serializeJson(d,out);sendJson(out);otaAutoRebootPending=true;otaAutoRebootAt=millis()+1400;
  },[]{
    HTTPUpload& u=server.upload();
    feedControllerWatchdog();
    if(u.status==UPLOAD_FILE_START){
      otaUploadAllowed=true;otaUploadOk=false;otaUploadResponseCode=403;otaRecoveryRequest=server.hasArg("recovery")&&server.arg("recovery")=="1";otaUploadError="";
      if(otaRecoveryRequest&&pinProtectionEnabled){uint32_t retry=pinRetryAfter();if(retry){otaUploadAllowed=false;otaUploadResponseCode=429;otaUploadError=String("Too many incorrect PIN attempts. Try again in ")+String(retry)+" seconds.";return;}String recoveryPin=server.header(RECOVERY_PIN_HEADER);if(!recoveryPin.length()&&server.hasArg("recoveryPin"))recoveryPin=server.arg("recoveryPin");uint8_t recoveryRole=ROLE_NONE;if(!verifyProfilePin("jason",recoveryPin,recoveryRole)){notePinFailure();otaUploadAllowed=false;otaUploadResponseCode=401;otaUploadError="Jason's four-digit PIN is required for emergency firmware recovery";return;}clearPinFailures();}
      if(!otaRecoveryRequest){uint8_t role=requestRole();if(role<ROLE_ADMIN){otaUploadAllowed=false;otaUploadResponseCode=role==ROLE_NONE?401:403;otaUploadError=role==ROLE_NONE?"A valid Jason session is required for routine firmware updates":"Only Jason can install routine firmware updates";return;}}
      String fn=u.filename;fn.toLowerCase();if(!fn.endsWith(".bin")){otaUploadAllowed=false;otaUploadResponseCode=400;otaUploadError="Select an app-only .bin firmware file";return;}
      if(!remoteUpdateTryClaimExternalOperation()){otaUploadAllowed=false;otaUploadResponseCode=409;otaUploadError="Another firmware operation is already active";return;}otaExternalClaimed=true;
      if(!Update.begin(UPDATE_SIZE_UNKNOWN,U_FLASH)){otaUploadAllowed=false;otaUploadResponseCode=500;otaUploadError=String("Unable to open OTA slot. Error ")+String(Update.getError());remoteUpdateReleaseExternalOperation();otaExternalClaimed=false;return;}
    }else if(u.status==UPLOAD_FILE_WRITE){
      if(otaUploadAllowed&&!otaUploadError.length()&&Update.write(u.buf,u.currentSize)!=u.currentSize){otaUploadResponseCode=500;otaUploadError=String("Firmware write failed. Error ")+String(Update.getError());Update.abort();otaUploadAllowed=false;if(otaExternalClaimed){remoteUpdateReleaseExternalOperation();otaExternalClaimed=false;}}
    }else if(u.status==UPLOAD_FILE_END){
      if(otaUploadAllowed&&!otaUploadError.length()){otaUploadOk=Update.end(true);if(!otaUploadOk){otaUploadResponseCode=500;otaUploadError=String("Firmware validation failed. Error ")+String(Update.getError());}}if(otaExternalClaimed){remoteUpdateReleaseExternalOperation();otaExternalClaimed=false;}
    }else if(u.status==UPLOAD_FILE_ABORTED){if(otaExternalClaimed){Update.abort();remoteUpdateReleaseExternalOperation();otaExternalClaimed=false;}otaUploadOk=false;otaUploadResponseCode=500;otaUploadError="Firmware upload aborted";}
  });
  server.on("/api/reboot",HTTP_POST,[]{if(!requireAdmin())return;if(remoteUpdateOperationBusy()||Update.isRunning()){server.send(409,"application/json","{\"ok\":false,\"error\":\"A firmware operation is already active\"}");return;}sendJson("{\"ok\":true,\"message\":\"Rebooting NanoC6\"}");otaAutoRebootPending=true;otaAutoRebootAt=millis()+700;});
  server.on("/api/rollback",HTTP_POST,[]{
    if(!requireAdmin())return;if(remoteUpdateOperationBusy()||Update.isRunning()){server.send(409,"application/json","{\"ok\":false,\"error\":\"A firmware operation is already active\"}");return;}const esp_partition_t* running=esp_ota_get_running_partition();const esp_partition_t* other=esp_ota_get_next_update_partition(running);
    if(!otaPartitionValid(other)){server.send(404,"text/plain","No valid previous firmware is available in the other OTA slot");return;}
    if(!remoteUpdateSetRollbackHold(ANDERSON_FIRMWARE_VERSION)){server.send(500,"text/plain","Could not save the rejected-release update hold");return;}
    if(esp_ota_set_boot_partition(other)!=ESP_OK){remoteUpdateClearHold();server.send(500,"text/plain","Could not select the previous firmware slot");return;}
    JsonDocument d;d["ok"]=true;d["message"]="Previous firmware selected and the current release is marked rejected.";d["rejectedVersion"]=ANDERSON_FIRMWARE_VERSION;d["legacyRollbackCaution"]="If the previous slot is older than 3.1.10, it cannot enforce the new update-hold key. Keep its Internet/OTA access blocked until you intentionally resume updates or install a newer fixed release.";String out;serializeJson(d,out);sendJson(out);
  });

  server.on("/api/wifi/scan",HTTP_GET,[]{
    if(!requireAdmin())return;
    static uint32_t scanStartedAt=0;
    int n=WiFi.scanComplete();
    if(n==WIFI_SCAN_RUNNING){
      if(scanStartedAt&&(uint32_t)(millis()-scanStartedAt)>20000UL){WiFi.scanDelete();scanStartedAt=0;server.send(504,"application/json","{\"ok\":false,\"error\":\"Wi-Fi scan timed out; retry the scan\"}");return;}
      JsonDocument d;d["scanning"]=true;d["elapsedMs"]=scanStartedAt?(uint32_t)(millis()-scanStartedAt):0;String out;serializeJson(d,out);sendJson(out,202);return;
    }
    if(n>=0){
      JsonDocument d;d["scanning"]=false;JsonArray a=d["networks"].to<JsonArray>();
      for(int i=0;i<n;i++){String ssid=WiFi.SSID(i);if(!ssid.length())continue;bool duplicate=false;for(JsonObject x:a){if(x["ssid"].as<String>()==ssid){duplicate=true;break;}}if(duplicate)continue;JsonObject x=a.add<JsonObject>();x["ssid"]=ssid;x["rssi"]=WiFi.RSSI(i);}
      WiFi.scanDelete();scanStartedAt=0;String out;serializeJson(d,out);sendJson(out);return;
    }
    // Do not reset an already-connected STA just to scan. In setup mode keep the
    // SoftAP alive, then run the radio scan asynchronously so WebServer stays responsive.
    if(setupAP)WiFi.mode(WIFI_AP_STA);else if(WiFi.status()!=WL_CONNECTED)WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);WiFi.scanDelete();delay(10);
    int started=WiFi.scanNetworks(true,true,false,300);
    if(started==WIFI_SCAN_FAILED){scanStartedAt=0;server.send(500,"application/json","{\"ok\":false,\"error\":\"NanoC6 could not start the Wi-Fi scan\"}");return;}
    scanStartedAt=millis();JsonDocument d;d["scanning"]=true;d["started"]=true;String out;serializeJson(d,out);sendJson(out,202);
  });
  server.on("/api/wifi",HTTP_POST,[]{
    if(!requireAdmin())return;if(firmwareOperationBusy()){server.send(409,"application/json","{\"ok\":false,\"error\":\"A firmware operation is already active\"}");return;}JsonDocument d;if(!body(d))return;String ssid=d["ssid"].as<String>(),pass=d["password"].as<String>();if(!ssid.length()){server.send(400,"text/plain","SSID required");return;}if(!store.saveWiFi(ssid,pass)){server.send(500,"text/plain","Wi-Fi settings could not be saved");return;}sendJson("{\"ok\":true}");delay(300);ESP.restart();
  });

  server.on("/api/wled/config",HTTP_POST,[]{
    if(!requireAdmin())return;if(newLighting()){server.send(409,"text/plain","New Lighting uses Surplife Bluetooth only");return;}
    if(firmwareOperationBusy()){server.send(409,"text/plain","A firmware operation is active");return;}
    JsonDocument d;if(!body(d))return;const int slot=d["slot"]|-1;
    if(slot<0||slot>1||!d["enabled"].is<bool>()||!d["host"].is<String>()){server.send(400,"text/plain","Slot, connection type and controller address are required");return;}
    String host=d["host"].as<String>();host.trim();host.toLowerCase();const bool enabled=d["enabled"].as<bool>();
    if((host.length()&&!validWledHost(host.c_str()))||(enabled&&!host.length())){server.send(400,"text/plain","Enter the controller IP address or hostname without a URL path or port");return;}
    AppSettings next=store.get();
    if(slot){next.wledHost2=host;next.wledEnabled2=enabled;}else{next.wledHost=host;next.wledEnabled=enabled;}
    if(next.wledEnabled&&next.wledEnabled2&&next.wledHost.equalsIgnoreCase(next.wledHost2)){server.send(400,"text/plain","House and Garage need different controller addresses");return;}
    if(!store.saveWled(next)){server.send(500,"text/plain","Wi-Fi controller settings could not be saved");return;}
    ble.refreshTransport((uint8_t)slot);ble.setTarget(0);applyRunning(true);sendJson(stateJson());
  });
  server.on("/api/wled/retry",HTTP_POST,[]{
    if(!requireAdmin())return;JsonDocument d;if(!body(d))return;int slot=d["slot"]|-1;
    if(slot<0||slot>1||!ble.usesWled((uint8_t)slot)){server.send(400,"text/plain","Select a configured Wi-Fi controller");return;}
    ble.retryWled((uint8_t)slot);sendJson(stateJson());
  });

  server.on("/api/ble/scan",HTTP_GET,[]{
    if(!requireAdmin())return;
    JsonDocument d;std::vector<BleFound> found;
    const bool completed=ble.consumeScanResults(found);
    if(!completed&&ble.connectedCount()<2){
      if(ble.scanInProgress()){d["scanning"]=true;String out;serializeJson(d,out);sendJson(out);return;}
      if(!ble.startScan()){server.send(409,"text/plain","Bluetooth scan could not start. Try again shortly.");return;}
      d["scanning"]=true;String out;serializeJson(d,out);sendJson(out,202);return;
    }
    d["scanning"]=false;d["radioScanPerformed"]=completed;
    JsonArray a=d["devices"].to<JsonArray>();
    const char* addresses[]={lightingAddress(0),lightingAddress(1)};
    const char* names[]={lightingControllerName(0),lightingControllerName(1)};
    for(uint8_t i=0;i<2;i++){
      JsonObject x=a.add<JsonObject>();x["name"]=names[i];x["address"]=addresses[i];x["connected"]=false;x["saved"]=false;x["seen"]=false;x["connectable"]=false;
      for(uint8_t j=0;j<2;j++){auto si=ble.slotInfo(j);if(!ble.usesWled(j)&&si.address.equalsIgnoreCase(addresses[i])){x["saved"]=true;x["connected"]=si.connected;x["slot"]=j;break;}}
      for(const auto& f:found)if(f.address.equalsIgnoreCase(addresses[i])){x["seen"]=true;x["rssi"]=f.rssi;x["addressType"]=f.addressType;x["connectable"]=f.connectable;break;}
    }
    String out;serializeJson(d,out);sendJson(out);
  });
  server.on("/api/ble/select",HTTP_POST,[]{
    if(!requireAdmin())return;JsonDocument d;if(!body(d))return;String addr=d["address"].as<String>();bool ok=ble.selectAndConnect(addr);if(ok){if(!store.saveBle()){server.send(500,"text/plain","Controller selected but its saved settings could not be verified");return;}ble.setTarget(0);applyRunning(true);}sendJson(stateJson(),ok?200:500);
  });
  server.on("/api/ble/remove",HTTP_POST,[]{
    if(!requireAdmin())return;if(!newLighting()){server.send(409,"text/plain","Old Lighting controllers are fixed");return;}JsonDocument d;if(!body(d))return;int slot=d["slot"]|-1;if(slot<0||slot>1){server.send(400,"text/plain","Invalid slot");return;}if(ble.usesWled((uint8_t)slot)){server.send(400,"text/plain","Use the connection settings to switch this controller back to Bluetooth");return;}ble.removeController(slot);if(!store.saveBle()){server.send(500,"text/plain","Controller removal could not be persisted");return;}ble.setTarget(0);sendJson(stateJson());
  });
  server.on("/api/ble/rename",HTTP_POST,[]{
    if(!requireAdmin())return;if(!newLighting()){server.send(409,"text/plain","Old Lighting controllers are fixed");return;}JsonDocument d;if(!body(d))return;int slot=d["slot"]|-1;String name=d["name"].as<String>();name.trim();if(slot<0||slot>1){server.send(400,"text/plain","Invalid slot");return;}if(!name.length()||name.length()>32){server.send(400,"text/plain","Controller name must be 1-32 characters");return;}if(!ble.renameController((uint8_t)slot,name)){server.send(404,"text/plain","Controller is not configured");return;}if(!store.saveBle()){server.send(500,"text/plain","Controller name could not be persisted");return;}sendJson(stateJson());
  });
  server.on("/api/ble/target",HTTP_POST,[]{
    if(!requireUser())return;uint8_t role=requestRole();JsonDocument d;if(!body(d))return;int t=d["target"]|0;if(t<0||t>2)t=0;if(role<ROLE_ADMIN&&t!=0){server.send(403,"application/json","{\"ok\":false,\"error\":\"Only Jason can select individual controllers\"}");return;}ble.setTarget(t);applyRunning(true);recordSceneState("manual-target");sendJson(stateJson());
  });
  server.on("/api/diagnostics",HTTP_GET,[]{
    if(!requireAdmin())return;
    JsonDocument d;AndersonDiagnostics::status(d.to<JsonObject>());
    String json;serializeJson(d,json);sendJson(json);
  });
  server.on("/api/diagnostics",HTTP_POST,[]{
    if(!requireAdmin())return;
    JsonDocument d;if(!body(d))return;
    if(!d["enabled"].is<bool>()){sendJson("{\"ok\":false,\"error\":\"Enabled must be true or false\"}",400);return;}
    const String token=d["token"]|String("");
    if(!AndersonDiagnostics::configure(token,d["enabled"].as<bool>())){
      sendJson("{\"ok\":false,\"error\":\"GitHub token must contain 40-159 URL-safe characters\"}",400);return;
    }
    JsonDocument out;AndersonDiagnostics::status(out.to<JsonObject>());out["ok"]=true;
    String json;serializeJson(out,json);sendJson(json);
  });
  server.onNotFound([](){server.send(404,"text/plain","Not found");});
}

static bool scheduledMaintenanceRebootDue(int32_t dayKey,uint16_t minute){
  const int32_t slotKey=dayKey*MAINTENANCE_REBOOT_COUNT+maintenanceRebootSlotForMinute(minute);
  if(!maintenanceRebootClockInitialized){maintenanceRebootClockInitialized=true;maintenanceRebootHandledSlot=slotKey;return false;}
  if(slotKey<=maintenanceRebootHandledSlot)return false;
  maintenanceRebootHandledSlot=slotKey;return true;
}
static void checkScheduledMaintenanceReboot(){
  if(Update.isRunning()||remoteUpdateOperationBusy()||otaAutoRebootPending||!timeValid())return;
  time_t now=time(nullptr);tm local{};if(!localtime_r(&now,&local))return;
  int32_t dayKey=maintenanceRebootDayKey(local);uint16_t minute=(uint16_t)(local.tm_hour*60+local.tm_min);
  if(!scheduledMaintenanceRebootDue(dayKey,minute))return;
  delay(40);ESP.restart();
}
void setup(){
  delay(500);pinMode(BLUE_LED,OUTPUT);pinMode(USER_BUTTON,INPUT_PULLUP);digitalWrite(BLUE_LED,HIGH);
  loopWatchdogActive=beginControllerWatchdog();WiFi.onEvent(onWiFiEvent);
  loadLightingOwner();store.begin();loadRadioTxSettings();loadPinAuthConfig();noteBootAttempt();connectWiFi();setupMdns();
  setupRoutes();server.begin();networkServerStarted=true;lastStationIp=(uint32_t)WiFi.localIP();
  remoteUpdateNoteBoot(ANDERSON_FIRMWARE_VERSION,ANDERSON_BUILD_COMMIT);
  if(remoteUpdateBootCheck(ANDERSON_FIRMWARE_VERSION,[]{server.handleClient();feedControllerWatchdog();})){delay(80);ESP.restart();return;}
  bootFirmwareCheckPending=false;
  if(bootRecoveryMode){digitalWrite(BLUE_LED,LOW);return;}
  AndersonDiagnostics::begin();
  eventStateBegin();eventCategoriesBegin();customFsReady=storageHealthCheck();if(customFsReady){migrateLegacyCustomStorage();if(!newLighting())runPaletteColorMigration();migrateMasterCalendarV1();settingsBackupInitialize();}seedMasterSceneFavoritesV4();loadEventColorTheme();loadEventColorPresetOverrides();loadEventOverrides();ble.begin(&store.get());bleTxReady=true;
#ifndef MOCK_BLE
  NimBLEDevice::setPower(bleTxDbm);
#endif
  runningTheme.name="Yellow";runningTheme.effect=Effect::Jump;runningTheme.colors[0]=newLighting()?newLightingPalette(3):0xE08700;runningTheme.colorCount=1;
  restoreFavoriteOverride();
  evaluateSchedule(true,"startup");if(!timeValid())recordSceneState("boot-await-time");if(timeValid())lastScheduleMinute=time(nullptr)/60;bootHealthyAfter=millis()+BOOT_HEALTHY_GRACE_MS;digitalWrite(BLUE_LED,LOW);
}
void loop(){
  const uint64_t loopStartUs=(uint64_t)esp_timer_get_time();
  if(bootRecoveryMode){
    server.handleClient();maintainWiFiConnection();
    if(!otaAutoRebootPending&&!Update.isRunning()){remoteUpdateAutoLoop(ANDERSON_FIRMWARE_VERSION);if(remoteUpdateConsumeRebootRequest()){otaAutoRebootPending=true;otaAutoRebootAt=millis()+1800;}}
    if(otaAutoRebootPending&&(int32_t)(millis()-otaAutoRebootAt)>=0){delay(40);ESP.restart();}
    feedControllerWatchdog();delay(4);return;
  }
  markBootHealthy();
  server.handleClient();ble.loop();
  if(ble.consumeConnectionChange()){applyRunning(true);recordSceneState("ble-reconnect");}
  maintainWiFiConnection();logWiFiConnectionState();AndersonDiagnostics::tick(firmwareOperationBusy());maybeWeeklySettingsBackup();checkScheduledMaintenanceReboot();
  if(!otaAutoRebootPending&&!Update.isRunning()){remoteUpdateAutoLoop(ANDERSON_FIRMWARE_VERSION);if(remoteUpdateConsumeRebootRequest()){otaAutoRebootPending=true;otaAutoRebootAt=millis()+1800;}}
  if(otaAutoRebootPending&&(int32_t)(millis()-otaAutoRebootAt)>=0){otaAutoRebootPending=false;delay(40);ESP.restart();}
  if(customScheduleRefreshPending&&(int32_t)(millis()-customScheduleRefreshAt)>=0){customScheduleRefreshPending=false;evaluateSchedule(true,"configuration");}
  uint32_t scheduleProbeNow=millis();if((uint32_t)(scheduleProbeNow-lastScheduleMinuteProbe)>=250UL){lastScheduleMinuteProbe=scheduleProbeNow;if(timeValid()){time_t scheduleMinute=time(nullptr)/60;if(scheduleMinute!=lastScheduleMinute){lastScheduleMinute=scheduleMinute;evaluateSchedule();}}else lastScheduleMinute=-1;}
  if(power)applyRunning(false);
  bool pressed=digitalRead(USER_BUTTON)==LOW;if(pressed && !buttonDown)buttonDown=millis();if(!pressed)buttonDown=0;
  if(buttonDown && millis()-buttonDown>5000){buttonDown=0;if(!firmwareOperationBusy()&&store.clearWiFi()){digitalWrite(BLUE_LED,HIGH);delay(500);ESP.restart();}}
  const uint64_t loopEndUs=(uint64_t)esp_timer_get_time();if(cpuWindowStartUs==0)cpuWindowStartUs=loopStartUs;cpuBusyUs+=loopEndUs-loopStartUs;const uint64_t cpuWindowUs=loopEndUs-cpuWindowStartUs;if(cpuWindowUs>=2000000ULL){uint64_t pct=(cpuBusyUs*100ULL+cpuWindowUs/2)/cpuWindowUs;if(pct>100)pct=100;cpuLoadPct=(uint8_t)pct;cpuBusyUs=0;cpuWindowStartUs=loopEndUs;}
  delay(4);
}
