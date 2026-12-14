#pragma once
#include <Arduino.h>
#include <Preferences.h>
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef DEVICE_ID
#define DEVICE_ID "aarav"
#endif
#ifndef WIFI_SSID
#define WIFI_SSID ""
#define WIFI_PASSWORD ""
#endif
#ifndef USE_BUTTONS
#define USE_BUTTONS 0
#endif

struct WifiNet { const char *ssid; const char *pass; };
struct RoiStats { int p01 = 0, p50 = 0, p995 = 0, spread = 0, mean = 0; float clipped = 0; };
struct CameraProfile { char id[25], ssid[33], pass[64]; };
static CameraProfile profile = {DEVICE_ID, WIFI_SSID, WIFI_PASSWORD};

static bool validProfile(const CameraProfile &p) {
  if (!p.id[0] || !p.ssid[0] || p.id[24] || p.ssid[32] || p.pass[63] ||
      strlen(p.pass)<8 || !strcmp(p.pass,"paste-from-the-app")) return false;
  for (const char *c=p.id; *c; ++c)
    if (!isalnum((unsigned char)*c) && *c!='-' && *c!='_') return false;
  for (const char *c=p.ssid; *c; ++c) if ((unsigned char)*c<32) return false;
  return true;
}

static void loadProfile() {
  Preferences prefs;
  if (!prefs.begin("glimpse",true)) return;
  CameraProfile saved = {};
  if (prefs.getBytesLength("network")==sizeof(saved) &&
      prefs.getBytes("network",&saved,sizeof(saved))==sizeof(saved) && validProfile(saved)) profile=saved;
  prefs.end();
}

static void testCameraUSB();

// USB only. No password echo or network provisioning endpoint.
static void usbSetup() {
  static char line[140];
  static size_t used=0;
  static bool overflow=false;
  for (int budget=160; budget>0 && Serial.available(); --budget) {
    int ch=Serial.read();
    if (ch<0) break;
    if (ch!='\r' && ch!='\n') {
      if (ch==0 || used>=sizeof(line)-1) overflow=true;
      else line[used++]=(char)ch;
      continue;
    }
    if (!used && !overflow) continue;
    line[used]=0;
    if (!overflow && !strcmp(line,"TEST")) {
      memset(line,0,sizeof(line)); used=0;
      testCameraUSB();
      continue;
    }
    bool reset=!overflow && !strcmp(line,"RESET WIFI");
    bool ok=false;
    CameraProfile p={};
    if (!overflow && !strncmp(line,"SET ",4)) {
      char *id=line+4, *ssid=strchr(id,'|');
      if (ssid) {
        *ssid++=0;
        char *pw=strchr(ssid,'|');
        if (pw) {
          *pw++=0;
          if (strlen(id)<sizeof(p.id) && strlen(ssid)<sizeof(p.ssid) && strlen(pw)<sizeof(p.pass)) {
            strcpy(p.id,id); strcpy(p.ssid,ssid); strcpy(p.pass,pw);
            ok=validProfile(p);
          }
        }
      }
    }
    memset(line,0,sizeof(line)); used=0; overflow=false;
    if (!ok && !reset) {
      Serial.println("Use SET boardID|networkName|password or RESET WIFI or TEST");
      continue;
    }
    Preferences prefs;
    bool stored=prefs.begin("glimpse",false);
    if (stored) {
      stored=reset ? prefs.clear() : prefs.putBytes("network",&p,sizeof(p))==sizeof(p);
      prefs.end();
    }
    if (stored) {
      Serial.println("Network settings saved. Restarting.");
      delay(200); ESP.restart();
    } else Serial.println("Could not write settings.");
  }
}
