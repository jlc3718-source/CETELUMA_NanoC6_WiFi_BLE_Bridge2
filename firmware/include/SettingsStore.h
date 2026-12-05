#pragma once
#include <Preferences.h>
#include "LightingProfile.h"
#include "Types.h"
class SettingsStore {
 public:
  void begin();
  AppSettings& get(){return s;}
  bool saveAll();
  bool saveSettings(const AppSettings& next);
  bool saveBle();
  bool saveWled(const AppSettings& next);
  bool saveWiFi(const String& ssid,const String& pass);
  bool clearWiFi();
 private:
  LightingPreferences prefs;
  AppSettings s;
  bool writeSettings(const AppSettings& value);
};
