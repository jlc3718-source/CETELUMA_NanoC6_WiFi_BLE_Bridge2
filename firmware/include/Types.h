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

inline const char* effectName(Effect e) {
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
