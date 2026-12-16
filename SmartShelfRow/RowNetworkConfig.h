#pragma once

#include <stdint.h>

// Fixed addresses are opt-in for the two shelves on the shared 172.20.10.0/28 hotspot.
// Other networks continue using DHCP with their original retry intervals.
namespace RowNetwork {
constexpr uint32_t STATIC_RETRY_MS = 2000;

// Some full-band scans exceed two seconds. Time the retry from their failure
// event, and use a separate guard only if the driver never reports a result.
struct JoinRetry {
  uint32_t since = 0;
  bool joining = false;
  bool firstFailure = true;

  void started(uint32_t at) {
    joining = true;
    since = at;
  }
  void finished(uint32_t at) {
    joining = false;
    since = at;
  }
  void disconnected(uint32_t at) {
    // Arduino-ESP32 4.0.0 retries the first failure once, even when automatic
    // reconnect is disabled. This flag belongs to the boot, not a single scan.
    if (firstFailure) {
      firstFailure = false;
      started(at);
    } else {
      finished(at);
    }
  }
  bool overdue(uint32_t now) const { return joining && now - since >= 10000; }
};

constexpr uint8_t hotspotHost(const char (&id)[6]) {
  return id[4] == '1' ? 11 : id[4] == '2' ? 12 : 0;
}

constexpr uint32_t retryMs(bool fixed, bool waitingForIp) {
  return fixed ? STATIC_RETRY_MS : (waitingForIp ? 30000 : 15000);
}

// Allow a fresh association the full interval to report its IP address.
constexpr bool retryDue(uint32_t now, uint32_t lastAttempt, bool fixed,
                        bool waitingForIp, uint32_t associatedAt) {
  const uint32_t interval = retryMs(fixed, waitingForIp);
  return now - lastAttempt >= interval &&
         (!fixed || !waitingForIp || now - associatedAt >= interval);
}
}  // namespace RowNetwork
