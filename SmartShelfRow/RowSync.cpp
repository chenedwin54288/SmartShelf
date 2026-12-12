#include "RowSync.h"

#if !defined(SMARTSHELF_SIMULATION) && __has_include("secrets.h")
#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <atomic>
#include <cstring>
#include <time.h>
#include "secrets.h"

namespace {
constexpr uint32_t RETRY_MS = 5000;
constexpr uint32_t DRAIN_MS = 6000;
constexpr time_t EARLIEST_VALID_TIME = 1704067200;
constexpr bool validRowId(const char (&id)[6]) {
  return id[0] == 'r' && id[1] == 'o' && id[2] == 'w' && id[3] == '-' &&
         id[4] >= '1' && id[4] <= '3' && id[5] == '\0';
}
static_assert(validRowId(ROW_ID), "ROW_ID must be row-1, row-2 or row-3");

// The sketch owns latest. The network task receives a copy, so a sleep
// request can never displace the final snapshot in the one-element queue.
struct SyncRequest {
  RowState state;
  uint32_t sleepId = 0;
  uint32_t requestedAt = 0;
};
SyncRequest latest;
uint32_t nextSleepId = 1;
std::atomic<uint32_t> stoppedSleepId{0};
QueueHandle_t pendingQueue = nullptr;
WiFiClientSecure tls;
PubSubClient mqtt(tls);
char eventsTopic[40];
char ackTopic[40];
uint32_t acknowledged = 0;
uint32_t sentRevision = 0;

void receiveAck(char *topic, uint8_t *payload, unsigned int length) {
  if (strcmp(topic, ackTopic) != 0 || length == 0 || length > 10) return;
  uint64_t revision = 0;
  for (unsigned i = 0; i < length; ++i) {
    if (payload[i] < '0' || payload[i] > '9') return;
    revision = revision * 10 + payload[i] - '0';
  }
  if (revision == sentRevision && revision > acknowledged) acknowledged = revision;
}

bool publish(const RowState &state) {
  char product[PRODUCT_LABEL_SIZE + 2] = "null";
  if (state.product[0]) snprintf(product, sizeof(product), "\"%s\"", state.product);
  char message[200];
  const int length = snprintf(message, sizeof(message),
      "{\"schema_version\":1,\"row_id\":\"%s\",\"revision\":%lu,"
      "\"product\":%s,\"count\":%u,\"alert\":\"%s\"}",
      ROW_ID, static_cast<unsigned long>(state.revision), product,
      static_cast<unsigned>(state.count), alertName(state.alert));
  return length > 0 && length < static_cast<int>(sizeof(message)) &&
         mqtt.publish(eventsTopic, message);
}

void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

bool drainFinished(const SyncRequest &request) {
  return request.sleepId && (request.state.revision <= acknowledged ||
                             millis() - request.requestedAt >= DRAIN_MS);
}

void syncTask(void *) {
  connectWiFi();
  tls.setCACert(AWS_ROOT_CA);
  tls.setCertificate(AWS_DEVICE_CERT);
  tls.setPrivateKey(AWS_DEVICE_PRIVATE_KEY);
  // An in-flight connect can outlast the drain grace period.
  tls.setConnectionTimeout(3000);
  tls.setHandshakeTimeout(4);
  mqtt.setServer(AWS_IOT_ENDPOINT, 8883);
  mqtt.setSocketTimeout(2);
  mqtt.setCallback(receiveAck);
  bool clockStarted = false;
  uint32_t lastConnect = millis() - RETRY_MS;
  uint32_t lastSend = 0;
  SyncRequest pending;

  for (;;) {
    xQueueReceive(pendingQueue, &pending, 0);
    if (drainFinished(pending)) {
      if (mqtt.connected()) mqtt.disconnect();
      tls.stop();
      WiFi.setAutoReconnect(false);
      if (!WiFi.mode(WIFI_OFF)) {
        WiFi.setAutoReconnect(true);
        vTaskDelay(pdMS_TO_TICKS(50));
        continue;
      }
      if (pending.state.revision > acknowledged) {
        Serial.println("AWS acknowledgement pending, retrying saved state on next wake");
      }
      stoppedSleepId.store(pending.sleepId);
      // An event may arrive before the sketch actually enters deep sleep.
      xQueueReceive(pendingQueue, &pending, portMAX_DELAY);
      connectWiFi();
      lastConnect = millis() - RETRY_MS;
      continue;
    }
    const uint32_t now = millis();
    if (WiFi.status() == WL_CONNECTED) {
      if (!clockStarted) {
        configTime(0, 0, "pool.ntp.org", "time.nist.gov");
        clockStarted = true;
      }
      if (time(nullptr) >= EARLIEST_VALID_TIME) {
        if (!mqtt.connected() && now - lastConnect >= RETRY_MS) {
          if (mqtt.connect(ROW_ID)) {
            if (!mqtt.subscribe(ackTopic, 1)) mqtt.disconnect();
          }
          lastConnect = millis();
        }
        if (mqtt.connected() && mqtt.loop()) {
          // A new revision or a sleep request may have arrived during TLS.
          xQueueReceive(pendingQueue, &pending, 0);
          const RowState &state = pending.state;
          if (!drainFinished(pending) && state.revision > acknowledged &&
              (state.revision != sentRevision || millis() - lastSend >= RETRY_MS) &&
              publish(state)) {
            sentRevision = state.revision;
            lastSend = millis();
          }
        }
      }
    } else if (mqtt.connected()) {
      tls.stop();
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
}

bool startRowSync() {
  if (pendingQueue) return true;
  snprintf(eventsTopic, sizeof(eventsTopic), "smartshelf/%s/events", ROW_ID);
  snprintf(ackTopic, sizeof(ackTopic), "smartshelf/%s/ack", ROW_ID);
  pendingQueue = xQueueCreate(1, sizeof(SyncRequest));
  if (!pendingQueue) return false;
  if (xTaskCreate(syncTask, "shelf-sync", 8192, nullptr, 1, nullptr) == pdPASS) return true;
  vQueueDelete(pendingQueue);
  pendingQueue = nullptr;
  return false;
}

void offerSnapshot(const RowState &state) {
  if (!pendingQueue || state.revision <= latest.state.revision) return;
  latest.state = state;
  latest.sleepId = 0;
  xQueueOverwrite(pendingQueue, &latest);
}

bool prepareRowSyncForSleep() {
  if (!pendingQueue) return true;
  if (!latest.sleepId) {
    latest.sleepId = nextSleepId++;
    latest.requestedAt = millis();
    xQueueOverwrite(pendingQueue, &latest);
  }
  return stoppedSleepId.load() == latest.sleepId;
}

void resumeRowSync() {
  if (!pendingQueue || !latest.sleepId) return;
  latest.sleepId = 0;
  xQueueOverwrite(pendingQueue, &latest);
}
#else
bool startRowSync() { return false; }
void offerSnapshot(const RowState &) {}
bool prepareRowSyncForSleep() { return true; }
void resumeRowSync() {}
#endif
