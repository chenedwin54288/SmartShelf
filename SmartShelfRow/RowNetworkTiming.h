#pragma once

#include "RowTiming.h"
#include "RowNetworkConfig.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_sntp.h>

// Wi-Fi and SNTP post timestamps from their own tasks. Only the sync task prints.
// The queue also retains events that precede the run-mode selection on cold boot.
namespace RowNetworkTiming {
enum class Kind { Begin, Associated, Ip, LostIp, Disconnected, Ntp };
struct Event {
  Kind kind;
  uint32_t at;
  unsigned reason;
};

inline QueueHandle_t events = nullptr;
inline RowLinkTiming link;
inline RowNetwork::JoinRetry join;
inline uint32_t clockStart = 0;
inline uint32_t clockWait = 0;

inline void post(Kind kind, unsigned reason = 0) {
  const Event event{kind, millis(), reason};
  if (events) xQueueSend(events, &event, 0);
}

inline void install() {
  events = xQueueCreate(24, sizeof(Event));
  if (!events) {
    Serial.println("TIMING network event queue unavailable");
    return;
  }
  WiFi.onEvent([](arduino_event_t *e) {
    switch (e->event_id) {
      case ARDUINO_EVENT_WIFI_STA_CONNECTED: post(Kind::Associated); break;
      case ARDUINO_EVENT_WIFI_STA_GOT_IP: post(Kind::Ip); break;
      case ARDUINO_EVENT_WIFI_STA_LOST_IP: post(Kind::LostIp); break;
      case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
        post(Kind::Disconnected, e->event_info.wifi_sta_disconnected.reason);
        break;
      default: break;
    }
  });
  esp_sntp_set_time_sync_notification_cb([](struct timeval *) { post(Kind::Ntp); });
}

inline void poll() {
  Event e;
  while (events && xQueueReceive(events, &e, 0) == pdTRUE) {
    switch (e.kind) {
      case Kind::Begin:
        link.begin(e.at);
        Serial.printf("TIMING t=%lu ms Wi-Fi start\n", (unsigned long)e.at);
        break;
      case Kind::Associated:
        join.finished(e.at);
        link.connected(e.at);
        Serial.printf("TIMING t=%lu ms Wi-Fi associated after %lu ms (including retries)\n",
                      (unsigned long)e.at, (unsigned long)link.associationMs());
        break;
      case Kind::Ip:
        link.gotIp(e.at);
        Serial.printf("TIMING t=%lu ms IP ready | ip_wait=%ld ms\n", (unsigned long)e.at,
                      link.hasLink ? long(link.addressMs()) : -1L);
        break;
      case Kind::LostIp:
        link.hasIp = false;
        Serial.printf("TIMING t=%lu ms IP lost\n", (unsigned long)e.at);
        break;
      case Kind::Disconnected:
        link.disconnected(e.at);
        // A voluntary leave can be queued just before a new attempt starts.
        if (e.reason != WIFI_REASON_ASSOC_LEAVE && e.reason != WIFI_REASON_STA_LEAVING) {
          join.disconnected(e.at);
        }
        Serial.printf("TIMING t=%lu ms Wi-Fi disconnected | reason=%u\n",
                      (unsigned long)e.at, e.reason);
        break;
      case Kind::Ntp:
        Serial.printf("TIMING t=%lu ms NTP reply\n", (unsigned long)e.at);
        break;
    }
  }
}

// PubSubClient calls Client::connect(host, port) inside mqtt.connect(). Mirror
// the ESP32 core's hostname lookup and certificate-authenticated connection
// once, then measure CONNACK separately. Never expose an unencrypted connection
// to PubSubClient. The hostname is required for SNI and certificate verification.
class TimedClient final : public WiFiClientSecure {
 public:
  using WiFiClientSecure::connect;
  void beginAttempt(uint32_t now) {
    dnsMs = setupMs = tlsMs = -1;
    transportEnd = now;
    failed = nullptr;
  }

  int connect(const char *host, uint16_t port) override {
    IPAddress address;
    const uint32_t start = millis();
    const bool resolved = Network.hostByName(host, address) == 1;
    const uint32_t dnsEnd = millis();
    dnsMs = dnsEnd - start;
    if (!resolved) {
      failed = "DNS";
      return 0;
    }
    // Core 4.0.0 exposes TCP plus TLS context setup and the handshake as two
    // steps. No application bytes are sent between them.
    setPlainStart();
    const bool opened = WiFiClientSecure::connect(address, port, host, _CA_cert, _cert, _private_key);
    const uint32_t setupEnd = millis();
    setupMs = setupEnd - dnsEnd;
    const bool secured = opened && startTLS() == 1;
    transportEnd = millis();
    if (opened) tlsMs = transportEnd - setupEnd;
    if (!secured) {
      // Both core failure paths already close the socket.
      _stillinPlainStart = false;
      failed = opened ? "TLS" : "TCP_setup";
      return 0;
    }
    return 1;
  }

  void report(uint32_t now, uint32_t attempt, bool success) const {
    // Repeat early stages here because USB can attach after Wi-Fi is ready.
    Serial.printf("TIMING t=%lu ms connect #%lu | Wi-Fi=%ld ip_wait=%ld clock_wait=%lu "
                  "DNS=%ld TCP_setup=%ld TLS=%ld MQTT=%ld ms | %s\n",
                  (unsigned long)now, (unsigned long)attempt,
                  link.hasLink ? long(link.associationMs()) : -1L,
                  link.hasLink && link.hasIp ? long(link.addressMs()) : -1L,
                  (unsigned long)clockWait, dnsMs, setupMs, tlsMs,
                  failed ? -1L : long(now - transportEnd),
                  success ? "connected" : (failed ? failed : "MQTT failed"));
  }

 private:
  long dnsMs = -1, setupMs = -1, tlsMs = -1;
  uint32_t transportEnd = 0;
  const char *failed = nullptr;
};
}  // namespace RowNetworkTiming
