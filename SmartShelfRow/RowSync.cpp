#include "RowSync.h"

#if !defined(SMARTSHELF_SIMULATION) && __has_include("secrets.h")
#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <cstring>
#include <time.h>
#include "secrets.h"

namespace {
constexpr uint32_t RETRY_MS = 5000;
constexpr time_t EARLIEST_VALID_TIME = 1704067200;
constexpr bool validRowId(const char (&id)[6]) {
  return id[0] == 'r' && id[1] == 'o' && id[2] == 'w' && id[3] == '-' &&
         id[4] >= '1' && id[4] <= '3' && id[5] == '\0';
}
static_assert(validRowId(ROW_ID), "ROW_ID must be row-1, row-2 or row-3");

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

void syncTask(void *) {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  tls.setCACert(AWS_ROOT_CA);
  tls.setCertificate(AWS_DEVICE_CERT);
  tls.setPrivateKey(AWS_DEVICE_PRIVATE_KEY);
  tls.setHandshakeTimeout(10);
  mqtt.setServer(AWS_IOT_ENDPOINT, 8883);
  mqtt.setSocketTimeout(5);
  mqtt.setCallback(receiveAck);
  bool clockStarted = false;
  uint32_t lastConnect = millis() - RETRY_MS;
  uint32_t lastSend = 0;
  RowState pending;

  for (;;) {
    xQueueReceive(pendingQueue, &pending, 0);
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
        if (mqtt.connected() && mqtt.loop() && pending.revision > acknowledged &&
            (pending.revision != sentRevision || now - lastSend >= RETRY_MS)) {
          if (publish(pending)) {
            sentRevision = pending.revision;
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
  snprintf(eventsTopic, sizeof(eventsTopic), "smartshelf/%s/events", ROW_ID);
  snprintf(ackTopic, sizeof(ackTopic), "smartshelf/%s/ack", ROW_ID);
  pendingQueue = xQueueCreate(1, sizeof(RowState));
  if (!pendingQueue) return false;
  if (xTaskCreate(syncTask, "shelf-sync", 8192, nullptr, 1, nullptr) == pdPASS) return true;
  vQueueDelete(pendingQueue);
  pendingQueue = nullptr;
  return false;
}

void offerSnapshot(const RowState &state) {
  if (pendingQueue) xQueueOverwrite(pendingQueue, &state);
}
#else
bool startRowSync() { return false; }
void offerSnapshot(const RowState &) {}
#endif
