#pragma once

#include "RowStrategy.h"
#include <cstring>

// The Wi-Fi experiment changes how C waits for events, never its decision rule.
enum class CWifi { Wake, Off, Connected };

struct RowSelection {
  RowMode mode = RowMode::Fusion;
  CWifi wifi = CWifi::Wake;

  bool offline() const { return mode == RowMode::LowPower && wifi == CWifi::Off; }
  bool deepSleep() const { return mode == RowMode::LowPower && wifi != CWifi::Connected; }
  const char *wifiName() const {
    return wifi == CWifi::Off ? "off" : wifi == CWifi::Connected ? "connected" : "wake";
  }

  // One NVS write keeps mode and policy together. Existing A/B/C/D values
  // retain their meaning, including reconnect-on-wake for a legacy C.
  uint8_t savedCode() const {
    if (offline()) return 'O';
    if (mode == RowMode::LowPower && wifi == CWifi::Connected) return 'K';
    return static_cast<uint8_t>(mode);
  }

  static RowSelection restore(uint8_t code) {
    if (code == 'O') return {RowMode::LowPower, CWifi::Off};
    if (code == 'K') return {RowMode::LowPower, CWifi::Connected};
    RowSelection result;
    parseMode(code, result.mode);
    return result;
  }

  static bool parse(const char *args, RowSelection &out) {
    RowSelection next;
    if (!parseMode(args[0], next.mode)) return false;
    if (args[1]) {
      if (next.mode != RowMode::LowPower) return false;
      if (!strcmp(args + 1, " off")) next.wifi = CWifi::Off;
      else if (!strcmp(args + 1, " connected")) next.wifi = CWifi::Connected;
      else if (strcmp(args + 1, " wake")) return false;
    }
    out = next;
    return true;
  }
};
