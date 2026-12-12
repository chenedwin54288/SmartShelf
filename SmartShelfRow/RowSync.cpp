#include "RowSync.h"
#include "RowVision.h"
#include <cstdlib>

#if !defined(SMARTSHELF_SIMULATION) && __has_include("secrets.h")
#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <atomic>
#include <cstring>
#include <time.h>
#include "secrets.h"
#if !SMARTSHELF_BENCH
#include "esp_random.h"
#endif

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

#if !SMARTSHELF_BENCH
constexpr size_t PHOTO_CHUNK_BYTES = 4096;
char photosTopic[40];
RowPhoto pendingPhoto;
portMUX_TYPE photoLock = portMUX_INITIALIZER_UNLOCKED;

// PubSubClient encodes a 16-bit remaining length, including the topic.
static_assert(PHOTO_JPEG_LIMIT + PHOTO_METADATA_LIMIT + 1 + sizeof(photosTopic) + 2 <= UINT16_MAX);

void captureId(char (&id)[33]) {
  constexpr char hex[] = "0123456789abcdef";
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  for (size_t i = 0; i < sizeof(bytes); ++i) {
    id[i * 2] = hex[bytes[i] >> 4];
    id[i * 2 + 1] = hex[bytes[i] & 0x0f];
  }
  id[32] = '\0';
}

bool publishPhoto(const RowPhoto &photo) {
  char id[33];
  captureId(id);
  char metadata[512];
  const size_t length = formatPhotoMetadata(photo, id, metadata, sizeof(metadata));
  if (!length) return true;

  if (!mqtt.beginPublish(photosTopic, length + photo.jpegSize, false) ||
      mqtt.write(reinterpret_cast<const uint8_t *>(metadata), length) != length) return false;
  for (size_t offset = 0; offset < photo.jpegSize;) {
    const size_t remaining = photo.jpegSize - offset;
    const size_t count = remaining < PHOTO_CHUNK_BYTES ? remaining : PHOTO_CHUNK_BYTES;
    if (!photo.fresh(static_cast<uint32_t>(time(nullptr))) ||
        mqtt.write(photo.jpeg + offset, count) != count) return false;
    offset += count;
  }
  return mqtt.endPublish() != 0;
}

void processPendingPhoto(bool connected, uint32_t epoch) {
  RowPhoto photo;
  portENTER_CRITICAL(&photoLock);
  if (connected || !pendingPhoto.fresh(epoch)) {
    photo = pendingPhoto;
    pendingPhoto = {};
  }
  portEXIT_CRITICAL(&photoLock);

  // Close the transport directly if a write leaves an incomplete MQTT packet.
  if (connected && photo.fresh(epoch) && !publishPhoto(photo)) tls.stop();
  free(photo.jpeg);
}
#endif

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
  if (!request.sleepId) return false;
  if (millis() - request.requestedAt >= DRAIN_MS) return true;
  if (request.state.revision > acknowledged) return false;
#if !SMARTSHELF_BENCH
  // A verification can produce a photo without changing the inventory revision.
  // Give it a publish attempt before C turns Wi-Fi off, within the same grace period.
  portENTER_CRITICAL(&photoLock);
  const bool photoPending = pendingPhoto.capturedAt != 0;
  portEXIT_CRITICAL(&photoLock);
  return !photoPending;
#else
  return true;
#endif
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
    const time_t epoch = time(nullptr);
    if (WiFi.status() == WL_CONNECTED) {
      if (!clockStarted) {
        configTime(0, 0, "pool.ntp.org", "time.nist.gov");
        clockStarted = true;
      }
      if (epoch >= EARLIEST_VALID_TIME) {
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
#if !SMARTSHELF_BENCH
    processPendingPhoto(mqtt.connected(), static_cast<uint32_t>(time(nullptr)));
#endif
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
}

bool startRowSync() {
  if (pendingQueue) return true;
  snprintf(eventsTopic, sizeof(eventsTopic), "smartshelf/%s/events", ROW_ID);
  snprintf(ackTopic, sizeof(ackTopic), "smartshelf/%s/ack", ROW_ID);
#if !SMARTSHELF_BENCH
  snprintf(photosTopic, sizeof(photosTopic), "smartshelf/%s/photos", ROW_ID);
#endif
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

#if !SMARTSHELF_BENCH
uint32_t rowPhotoTime() {
  if (!pendingQueue) return 0;
  const time_t epoch = time(nullptr);
  return epoch >= EARLIEST_VALID_TIME ? static_cast<uint32_t>(epoch) : 0;
}

void offerRowPhoto(const RowPhoto &photo) {
  const auto epoch = rowPhotoTime();
  RowPhoto discarded = photo;
  portENTER_CRITICAL(&photoLock);
  if (photo.supersedes(pendingPhoto, epoch)) {
    discarded = pendingPhoto;
    pendingPhoto = photo;
  }
  portEXIT_CRITICAL(&photoLock);
  free(discarded.jpeg);
}
#endif
#else
bool startRowSync() { return false; }
void offerSnapshot(const RowState &) {}
bool prepareRowSyncForSleep() { return true; }
void resumeRowSync() {}
#endif

#if defined(SMARTSHELF_SIMULATION) || !__has_include("secrets.h") || SMARTSHELF_BENCH
uint32_t rowPhotoTime() { return 0; }
void offerRowPhoto(const RowPhoto &photo) { free(photo.jpeg); }
#endif
