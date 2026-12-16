#include "RowSync.h"
#include <cstdlib>

#if __has_include("secrets.h")
#include "RowVision.h"
#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <atomic>
#include <cstring>
#include <time.h>
#include "esp_random.h"
#include "secrets.h"

namespace {
constexpr uint32_t RETRY_MS = 5000;
constexpr uint32_t DRAIN_MS = 6000;
constexpr uint32_t MODE_REPORT_MS = 30000;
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
QueueHandle_t detectionResults = nullptr;
WiFiClientSecure tls;
PubSubClient mqtt(tls);
char eventsTopic[40];
char ackTopic[40];
std::atomic<uint32_t> acknowledged{0};
// Only the network worker operates the radio after startup. The sketch and
// camera task can inhibit new work immediately, including during a TLS retry.
std::atomic<bool> offline{false};
std::atomic<bool> radioStopped{true};
std::atomic<bool> mqttOnline{false};
uint32_t sentRevision = 0;
StartupMode selectedMode = StartupMode::Running;
bool wifiStarted = false;
bool syncStarted = false;
bool testCameraReady = false;
char bootId[DETECTION_ID_SIZE];
char modeTopic[40];
char detectionRequestTopic[40];
char detectionResultTopic[40];
uint32_t lastDetectionSequence = 0;

constexpr size_t PHOTO_CHUNK_BYTES = 4096;
char photosTopic[40];
RowPhoto pendingPhoto;
portMUX_TYPE photoLock = portMUX_INITIALIZER_UNLOCKED;

// PubSubClient encodes a 16-bit remaining length, including the topic.
static_assert(PHOTO_JPEG_LIMIT + PHOTO_METADATA_LIMIT + 1 + sizeof(detectionResultTopic) + 2 <= UINT16_MAX);

void makeId(char (&id)[DETECTION_ID_SIZE]) {
  constexpr char hex[] = "0123456789abcdef";
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  for (size_t i = 0; i < sizeof(bytes); ++i) {
    id[i * 2] = hex[bytes[i] >> 4];
    id[i * 2 + 1] = hex[bytes[i] & 0x0f];
  }
  id[32] = '\0';
}

bool publishJpeg(const char *topic, const char *metadata, size_t length, const RowPhoto &photo,
                 uint32_t deadline = UINT32_MAX) {
  if (!mqtt.beginPublish(topic, length + photo.jpegSize, false) ||
      mqtt.write(reinterpret_cast<const uint8_t *>(metadata), length) != length) return false;
  for (size_t offset = 0; offset < photo.jpegSize;) {
    const size_t remaining = photo.jpegSize - offset;
    const size_t count = remaining < PHOTO_CHUNK_BYTES ? remaining : PHOTO_CHUNK_BYTES;
    const uint32_t epoch = time(nullptr);
    if (epoch >= deadline || !photo.fresh(epoch) ||
        mqtt.write(photo.jpeg + offset, count) != count) return false;
    offset += count;
  }
  return mqtt.endPublish() != 0;
}

bool publishPhoto(const RowPhoto &photo) {
  char id[DETECTION_ID_SIZE];
  makeId(id);
  char metadata[512];
  const size_t length = formatPhotoMetadata(photo, id, metadata, sizeof(metadata));
  return !length || publishJpeg(photosTopic, metadata, length, photo);
}

void processDetectionResult(bool connected, uint32_t epoch) {
  DetectionResult result;
  if (!detectionResults || xQueuePeek(detectionResults, &result, 0) != pdTRUE) return;
  if (!connected && epoch < result.request.deadline) return;
  if (xQueueReceive(detectionResults, &result, 0) != pdTRUE) return;
  if (connected && epoch < result.request.deadline) {
    // cJSON needs extra space while writing into a preallocated buffer.
    static char metadata[PHOTO_METADATA_LIMIT + 8];
    const size_t length = formatDetectionResult(result, metadata, sizeof(metadata));
    if (length && !publishJpeg(detectionResultTopic, metadata, length, result.photo, result.request.deadline)) {
      tls.stop();
    }
  }
  free(result.photo.jpeg);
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

void receiveAck(char *topic, uint8_t *payload, unsigned int length) {
  if (strcmp(topic, ackTopic) != 0 || length == 0 || length > 10) return;
  uint64_t revision = 0;
  for (unsigned i = 0; i < length; ++i) {
    if (payload[i] < '0' || payload[i] > '9') return;
    revision = revision * 10 + payload[i] - '0';
  }
  if (revision == sentRevision && revision > acknowledged) acknowledged = revision;
}

void receiveMessage(char *topic, uint8_t *payload, unsigned int length) {
  if (selectedMode == StartupMode::Running) {
    receiveAck(topic, payload, length);
    return;
  }
  if (!testCameraReady || strcmp(topic, detectionRequestTopic) != 0) return;
  DetectionRequest request;
  const auto epoch = rowPhotoTime();
  if (!epoch || !parseDetectionRequest(payload, length, request) || strcmp(request.bootId, bootId) != 0 ||
      request.sequence <= lastDetectionSequence || request.deadline <= epoch || request.deadline - epoch > 35) return;
  if (queueTestCapture(request)) lastDetectionSequence = request.sequence;
}

void reportMode() {
  char message[128];
  snprintf(message, sizeof(message), "{\"schema_version\":1,\"boot_id\":\"%s\",\"mode\":\"%s\",\"camera_ready\":%s}",
           bootId, selectedMode == StartupMode::Test ? "test" : "running", testCameraReady ? "true" : "false");
  mqtt.publish(modeTopic, message);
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
  radioStopped = false;
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

bool drainFinished(const SyncRequest &request) {
  if (!request.sleepId) return false;
  if (millis() - request.requestedAt >= DRAIN_MS) return true;
  if (request.state.revision > acknowledged) return false;
  // A verification can produce a photo without changing the inventory revision.
  // Give it a publish attempt before C turns Wi-Fi off, within the same grace period.
  portENTER_CRITICAL(&photoLock);
  const bool photoPending = pendingPhoto.capturedAt != 0;
  portEXIT_CRITICAL(&photoLock);
  return !photoPending;
}

void syncTask(void *) {
  tls.setCACert(AWS_ROOT_CA);
  tls.setCertificate(AWS_DEVICE_CERT);
  tls.setPrivateKey(AWS_DEVICE_PRIVATE_KEY);
  // A blocking connection may outlast the grace period for Mode C.
  tls.setConnectionTimeout(3000);
  tls.setHandshakeTimeout(selectedMode == StartupMode::Test ? 10 : 4);
  mqtt.setServer(AWS_IOT_ENDPOINT, 8883);
  mqtt.setSocketTimeout(selectedMode == StartupMode::Test ? 5 : 2);
  mqtt.setCallback(receiveMessage);
  bool clockStarted = false;
  uint32_t lastConnect = millis() - RETRY_MS;
  uint32_t lastSend = 0;
  uint32_t lastModeReport = 0;
  SyncRequest pending;

  for (;;) {
    if (pendingQueue) xQueueReceive(pendingQueue, &pending, 0);
    if (offline || drainFinished(pending)) {
      if (!radioStopped) {
        mqttOnline = false;
        if (mqtt.connected()) mqtt.disconnect();
        tls.stop();
        WiFi.setAutoReconnect(false);
        if (!WiFi.mode(WIFI_OFF)) {
          vTaskDelay(pdMS_TO_TICKS(50));
          continue;
        }
        radioStopped = true;
      }
      if (!offline && pending.state.revision > acknowledged) {
        Serial.println("AWS acknowledgement pending, retrying saved state on next wake");
      }
      stoppedSleepId.store(pending.sleepId);
      // A new inventory snapshot can arrive while offline. Recheck the
      // requested policy before powering up, even for a cancelled sleep.
      xQueueReceive(pendingQueue, &pending, portMAX_DELAY);
      continue;
    }
    if (radioStopped) {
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
            const char *topic = selectedMode == StartupMode::Running ? ackTopic : detectionRequestTopic;
            if (!mqtt.subscribe(topic, 1)) mqtt.disconnect();
            lastModeReport = now - MODE_REPORT_MS;
          }
          lastConnect = millis();
        }
        if (mqtt.connected() && mqtt.loop()) {
          // Running owns the inventory queue. Test only handles camera requests.
          // Recheck after TLS in case the latest revision or sleep ID changed.
          if (pendingQueue) xQueueReceive(pendingQueue, &pending, 0);
          const RowState &state = pending.state;
          if (!offline && !drainFinished(pending)) {
            if (state.revision > acknowledged &&
                (state.revision != sentRevision || millis() - lastSend >= RETRY_MS) &&
                publish(state)) {
              sentRevision = state.revision;
              lastSend = millis();
            }
            if (now - lastModeReport >= MODE_REPORT_MS) {
              reportMode();
              lastModeReport = now;
            }
          }
        }
      }
    } else if (mqtt.connected()) {
      tls.stop();
    }
    mqttOnline = mqtt.connected();
    if (offline) continue;
    const auto currentEpoch = static_cast<uint32_t>(time(nullptr));
    if (selectedMode == StartupMode::Running) processPendingPhoto(mqtt.connected(), currentEpoch);
    else processDetectionResult(mqtt.connected(), currentEpoch);
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
}

void startRowNetwork() {
  if (wifiStarted || offline) return;
  connectWiFi();
  wifiStarted = true;
}

bool rowWifiConnected() { return WiFi.status() == WL_CONNECTED; }

RowLink rowLink() {
  const bool stopped = radioStopped.load();
  const bool associated = !stopped && rowWifiConnected();
  return {stopped ? "off" : offline ? "stopping" : associated ? "connected" : "connecting",
          associated && mqttOnline, acknowledged.load()};
}

void setRowOffline(bool disabled) {
  if (offline.exchange(disabled) == disabled) return;
  if (disabled) {
    RowPhoto discarded;
    portENTER_CRITICAL(&photoLock);
    discarded = pendingPhoto;
    pendingPhoto = {};
    portEXIT_CRITICAL(&photoLock);
    free(discarded.jpeg);
  }
  // Snapshot and policy changes use the same wake-up path. The latest
  // revision survives offline use, but photos are never queued for replay.
  latest.sleepId = 0;
  if (pendingQueue) xQueueOverwrite(pendingQueue, &latest);
  else if (disabled && wifiStarted) {
    WiFi.setAutoReconnect(false);
    if (WiFi.mode(WIFI_OFF)) {
      radioStopped = true;
      wifiStarted = false;
    }
  }
}

bool startRowSync(StartupMode mode, bool cameraReady) {
  if (syncStarted) return mode == selectedMode;
  startRowNetwork();
  selectedMode = mode;
  makeId(bootId);
  snprintf(eventsTopic, sizeof(eventsTopic), "smartshelf/%s/events", ROW_ID);
  snprintf(ackTopic, sizeof(ackTopic), "smartshelf/%s/ack", ROW_ID);
  snprintf(photosTopic, sizeof(photosTopic), "smartshelf/%s/photos", ROW_ID);
  snprintf(modeTopic, sizeof(modeTopic), "smartshelf/%s/mode", ROW_ID);
  snprintf(detectionRequestTopic, sizeof(detectionRequestTopic), "smartshelf/%s/detect/request", ROW_ID);
  snprintf(detectionResultTopic, sizeof(detectionResultTopic), "smartshelf/%s/detect/result", ROW_ID);
  if (mode == StartupMode::Running) {
    pendingQueue = xQueueCreate(1, sizeof(SyncRequest));
    if (!pendingQueue) return false;
  } else if (cameraReady && mqtt.setBufferSize(512)) {
    detectionResults = xQueueCreate(1, sizeof(DetectionResult));
  }
  testCameraReady = mode == StartupMode::Test && detectionResults;
  if (xTaskCreate(syncTask, "shelf-sync", 8192, nullptr, 1, nullptr) == pdPASS) {
    syncStarted = true;
    return true;
  }
  if (pendingQueue) vQueueDelete(pendingQueue);
  if (detectionResults) vQueueDelete(detectionResults);
  pendingQueue = nullptr;
  detectionResults = nullptr;
  return false;
}

void offerSnapshot(const RowState &state) {
  if (!pendingQueue || state.revision <= latest.state.revision) return;
  latest.state = state;
  latest.sleepId = 0;
  xQueueOverwrite(pendingQueue, &latest);
}

bool prepareRowSyncForSleep() {
  if (!pendingQueue) {
    // The boot selector may have started Wi-Fi before queue or task allocation failed.
    if (selectedMode == StartupMode::Test) return false;
    if (!wifiStarted) return true;
    WiFi.setAutoReconnect(false);
    return WiFi.mode(WIFI_OFF);
  }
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

uint32_t rowPhotoTime() {
  if (offline || (!pendingQueue && !detectionResults)) return 0;
  const time_t epoch = time(nullptr);
  return epoch >= EARLIEST_VALID_TIME ? static_cast<uint32_t>(epoch) : 0;
}

void offerRowPhoto(const RowPhoto &photo) {
  const auto epoch = rowPhotoTime();
  RowPhoto discarded = photo;
  portENTER_CRITICAL(&photoLock);
  if (!offline && photo.supersedes(pendingPhoto, epoch)) {
    discarded = pendingPhoto;
    pendingPhoto = photo;
  }
  portEXIT_CRITICAL(&photoLock);
  free(discarded.jpeg);
}

void offerDetectionResult(const DetectionResult &result) {
  if (detectionResults && xQueueSend(detectionResults, &result, 0) == pdTRUE) return;
  free(result.photo.jpeg);
}
#else
void startRowNetwork() {}
bool rowWifiConnected() { return false; }
void setRowOffline(bool) {}
RowLink rowLink() { return {"unavailable", false, 0}; }
bool startRowSync(StartupMode, bool) { return false; }
void offerSnapshot(const RowState &) {}
bool prepareRowSyncForSleep() { return true; }
void resumeRowSync() {}
uint32_t rowPhotoTime() { return 0; }
void offerRowPhoto(const RowPhoto &photo) { free(photo.jpeg); }
void offerDetectionResult(const DetectionResult &result) { free(result.photo.jpeg); }
#endif
