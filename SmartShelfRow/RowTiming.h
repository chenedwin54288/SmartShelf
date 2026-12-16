#pragma once

#include <stdint.h>

// Monotonic milliseconds since this boot. Subtraction also handles millis() wrap.
// An ACK identifies the revision/capture, never an individual retransmission.
struct RowAckTiming {
  uint32_t first = 0;
  uint32_t latest = 0;
  uint32_t attempts = 0;

  void sent(uint32_t now) {
    if (!attempts) first = now;
    latest = now;
    if (attempts < UINT32_MAX) ++attempts;
  }

  uint32_t sinceFirst(uint32_t now) const { return now - first; }
  uint32_t sinceLatest(uint32_t now) const { return now - latest; }
};

// The first cold boot can spend time in the startup menu after getting an IP.
// Keep that time separate from association and address acquisition.
struct RowLinkTiming {
  uint32_t started = 0;
  uint32_t associated = 0;
  uint32_t ipReady = 0;
  bool hasLink = false;
  bool hasIp = false;

  void begin(uint32_t now) { *this = {}; started = now; }
  void connected(uint32_t now) { associated = now; hasLink = true; hasIp = false; }
  void gotIp(uint32_t now) { ipReady = now; hasIp = true; }
  void disconnected(uint32_t now) {
    // Exclude time spent online, but keep failed associations in the retry window.
    if (hasIp) started = now;
    hasLink = hasIp = false;
  }
  uint32_t associationMs() const { return associated - started; }
  uint32_t addressMs() const { return ipReady - associated; }
};
