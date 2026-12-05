#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "LightingOwnership.h"

// The running profile is fixed for the life of a boot. A verified persistent
// selection followed by ESP.restart() guarantees that workers, scan callbacks,
// pending packets and the old GATT links cannot survive into the new profile.
inline LightingSystem& lightingBootOwner(){static LightingSystem owner=LightingSystem::Old;return owner;}
inline bool newLighting(){return lightingBootOwner()==LightingSystem::New;}
inline void loadLightingOwner(){Preferences p;if(p.begin("anderson-mode",true)){lightingBootOwner()=p.getUChar("owner",0)==1?LightingSystem::New:LightingSystem::Old;p.end();}}
inline bool saveNextLightingOwner(LightingSystem owner){Preferences p;if(!p.begin("anderson-mode",false))return false;const uint8_t value=uint8_t(owner);const bool ok=(p.getUChar("owner",255)==value||p.putUChar("owner",value)>0)&&p.getUChar("owner",255)==value;p.end();return ok;}

// Only these lighting-specific namespaces are mapped. Network, PIN/auth,
// diagnostic credentials, OTA state and radio settings remain shared.
inline const char* lightingNamespace(const char* ns){
  if(!newLighting())return ns;
  const char* const from[]={"anderson","anderson-evst","anderson-cat","anderson-colors","anderson-event","anderson-evpal","anderson-favrun","anderson-preset","anderson-csched","anderson-ids","anderson-bkup"};
  const char* const to[]={"new-light","new-evst","new-cat","new-colors","new-event","new-evpal","new-favrun","new-preset","new-csched","new-ids","new-bkup"};
  for(size_t i=0;i<sizeof(from)/sizeof(from[0]);++i)if(!strcmp(ns,from[i]))return to[i];
  return ns;
}
class LightingPreferences:public Preferences {
 public:
  bool begin(const char* ns,bool readOnly=false,const char* partition=nullptr){return Preferences::begin(lightingNamespace(ns),readOnly,partition);}
};
inline const char* lightingBackupPath(const char* path){
  if(!newLighting())return path;
  if(!strcmp(path,"/settings-v2-0.json"))return "/new-settings-0.json";
  if(!strcmp(path,"/settings-v2-1.json"))return "/new-settings-1.json";
  if(!strcmp(path,"/settings-restore-rollback.json"))return "/new-settings-rollback.json";
  return path;
}
inline uint32_t newLightingPalette(size_t i){
  static constexpr uint32_t colors[]={0xFF0000,0xFF1D00,0xFF006F,0xFFF800,0x00FF0B,0x00FFFF,0x0000FF,0x720080,0xFFFFFF,0x00B4B4,0x0096FF,0xFFA000,0xFF00E8,0x080078,0xFF0000,0xE9F0FF};
  return i<16?colors[i]:0;
}
inline bool newLightingAddress(const String& s){return s.equalsIgnoreCase("08:65:f0:86:a7:0c")||s.equalsIgnoreCase("08:65:f0:86:b1:dd");}
inline const char* lightingAddress(uint8_t i){return newLighting()?(i?"08:65:f0:86:b1:dd":"08:65:f0:86:a7:0c"):(i?"be:68:b3:01:f0:19":"be:68:5c:0f:ef:0f");}
inline const char* lightingControllerName(uint8_t i){return newLighting()?(i?"DeviceB1DD":"DeviceA70C"):(i?"ELK-BLEDDM E3":"ELK-BLEDDM 8F");}
