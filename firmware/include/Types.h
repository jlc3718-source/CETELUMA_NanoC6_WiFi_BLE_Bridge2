#pragma once
#include <Arduino.h>

// Append new effects so the numeric values of existing saved/built-in effects never shift.
enum class Effect : uint8_t { Jump=0, Breath=1, Strobe=2, Solid=4 };
enum class EventKind : uint8_t { Holiday, Awareness, Seasonal };
enum class RuleType : uint8_t { Fixed, Month, NthWeekday, LastWeekday, EasterOffset, Hanukkah, MonthEnd, YearTable };

struct Theme {
  String name = "Warm White";
  Effect effect = Effect::Jump;
  uint32_t colors[8] = {0xFFF1C7};
  uint8_t colorCount = 1;
  uint8_t nativeVariant=0,nativeDirection=1,nativeDensity=100,nativeRate=0;
};

struct EventDef {
  const char* id;
  const char* name;
  EventKind kind;
  RuleType rule;
  int8_t month;
  int8_t day;
  int8_t weekday;
  int8_t nth;
  int16_t offsetDays;
  uint8_t durationDays;
  Effect effect;
  uint8_t colorCount;
  uint32_t colors[6];
};

struct AppSettings {
  String ssid;
  String password;
  String tz = "EST5EDT,M3.2.0,M11.1.0";
  uint16_t onMinutes = 17 * 60;
  uint16_t offMinutes = 23 * 60;
  uint8_t leadDays = 2;
  uint8_t trailDays = 0;
  uint8_t overlap = 0;
  bool schedulerEnabled = true;
  bool schedule2Enabled = true;
  bool schedule1StartAtDusk = false;
  uint16_t schedule2EndMinutes = 6 * 60;
  bool schedule2EndAtDawn = true;
  uint8_t schedule2Brightness = 10;
  uint64_t enabledMask = UINT64_MAX;
  uint64_t favoriteMask = 0;
  String bleAddress;
  String bleAddress2;
  String bleName;
  String bleName2;
  uint8_t bleProtocol = 0;
  uint8_t bleProtocol2 = 0;
  uint16_t pixelCount = 100;
  // Opt-in Wi-Fi transports. Original BLE identities stay intact for rollback.
  bool wledEnabled = false;
  bool wledEnabled2 = false;
  String wledHost;
  String wledHost2;
};

// Native mode numbers occupy a disjoint, backwards-compatible enum range.
inline bool isNativeEffect(Effect e){const uint8_t v=uint8_t(e);return (v>=33&&v<=54)||v==133||v==134;}
inline Effect nativeEffect(uint8_t mode){return ((mode>=1&&mode<=22)||mode==101||mode==102)?Effect(mode+32):Effect::Jump;}
inline uint8_t nativeEffectMode(Effect e){return isNativeEffect(e)?uint8_t(e)-32:(e==Effect::Solid?102:e==Effect::Strobe?11:e==Effect::Breath?9:10);}
inline const char* nativeEffectName(uint8_t mode){
  static constexpr const char* names[]={"Wave","Meteor","Streamer","Building Blocks","Flowing Water","Chase","Horse racing","Cycle","Breathe","Jump","Strobe","Twinkling stars","Stars wink","Warning","Collision","Fireworks","Comet","Gradient Meteor","Volcano","Superluminal","Rainbow Bridge","Gradient Overlay"};
  if(mode>=1&&mode<=22)return names[mode-1];
  return mode==101?"Static Gradient":mode==102?"Static Fill":"Jump";
}
inline Effect nativeEffectFromString(const String& s){
  for(uint8_t i=1;i<=22;++i)if(s==nativeEffectName(i))return nativeEffect(i);
  if(s=="Static Gradient")return nativeEffect(101);
  if(s=="Static Fill"||s=="Solid"||s=="Static")return nativeEffect(102);
  if(s=="Flash")return nativeEffect(11);
  if(s=="Breath")return nativeEffect(9);
  return nativeEffect(10);
}
inline const char* effectName(Effect e) {
  if(isNativeEffect(e))return nativeEffectName(nativeEffectMode(e));
  switch(e) {
    case Effect::Jump: return "Jump";
    case Effect::Breath: return "Flash"; // Temporarily retired: present as Flash.
    case Effect::Strobe: return "Flash";
    case Effect::Solid: return "Solid";
  }
  return "Jump";
}

inline Effect effectFromString(const String& s) {
  // Breath rendering is retained but temporarily unavailable; unrelated retired
  // legacy names remain mapped to safe supported effects.
  if (s=="Breath" || s=="Pulse") return Effect::Strobe;
  if (s=="Flash" || s=="Strobe" || s=="Twinkle") return Effect::Strobe;
  if (s=="Gradient" || s=="Fade" || s=="Rainbow" || s=="Fire" || s=="Water") return Effect::Jump;
  if (s=="Solid" || s=="Static") return Effect::Solid;
  // Jump remains the safe replacement for Chase/Meteor/Candy Cane and unknown names.
  return Effect::Jump;
}

inline const char* kindName(EventKind k) {
  return k==EventKind::Holiday ? "holiday" : (k==EventKind::Awareness ? "awareness" : "seasonal");
}
