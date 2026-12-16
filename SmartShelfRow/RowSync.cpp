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

// The sketch owns the latest request and sends the entire snapshot with each
// sleep command, so a sleep command cannot displace an inventory update.
struct SyncRequest {
  RowState state;
  uint32_t sleepId = 0;
  uint32_t requestedAt = 0;
};
SyncRequest latest;
uint32_t nextSleepId = 0;
std::atomic<uint32_t> stoppedSleepId{0};
QueueHandle_t pendingQueue = nullptr;
QueueHandle_t detectionResults = nullptr;
WiFiClientSecure tls;
PubSubClient mqtt(tls);
char eventsTopic[40];
char ackTopic[40];
uint32_t acknowledged = 0;
uint32_t sentRevision = 0;
RowMode selectedMode = RowMode::Running;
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
static_assert(PHOTO_JPEG_LIMIT + PHOTO_METADATA_LIMIT + 1 + sizeof(photosTopic) + 2 <= UINT16_MAX);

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
  const uint32_t now = millis();
  if ((connected && epoch >= EARLIEST_VALID_TIME) || !pendingPhoto.freshSinceCapture(now)) {
    photo = pendingPhoto;
    pendingPhoto = {};
  }
  portEXIT_CRITICAL(&photoLock);

  // Close the transport directly if a write leaves an incomplete MQTT packet.
  if (connected && epoch >= EARLIEST_VALID_TIME && photo.stampForUpload(epoch, now) &&
      !publishPhoto(photo)) tls.stop();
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
  if (selectedMode == RowMode::Running) {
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
           bootId, selectedMode == RowMode::Test ? "test" : "running", testCameraReady ? "true" : "false");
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
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

bool drainFinished(const SyncRequest &request) {
  if (!request.sleepId) return false;
  const uint32_t now = millis();
  if (now - request.requestedAt >= DRAIN_MS) return true;
  if (request.state.revision > acknowledged) return false;
  portENTER_CRITICAL(&photoLock);
  const bool hasPhoto = pendingPhoto.reasons != 0;
  portEXIT_CRITICAL(&photoLock);
  return !hasPhoto;
}

bool stopNetwork() {
  if (mqtt.connected()) mqtt.disconnect();
  tls.stop();
  WiFi.setAutoReconnect(false);
  return WiFi.mode(WIFI_OFF);
}

void syncTask(void *) {
  tls.setCACert(AWS_ROOT_CA);
  tls.setCertificate(AWS_DEVICE_CERT);
  tls.setPrivateKey(AWS_DEVICE_PRIVATE_KEY);
  if (selectedMode == RowMode::Running) tls.setConnectionTimeout(3000);
  tls.setHandshakeTimeout(selectedMode == RowMode::Test ? 10 : 4);
  mqtt.setServer(AWS_IOT_ENDPOINT, 8883);
  mqtt.setSocketTimeout(selectedMode == RowMode::Test ? 5 : 2);
  mqtt.setCallback(receiveMessage);
  bool clockStarted = false;
  bool radioStopped = false;
  uint32_t lastConnect = millis() - RETRY_MS;
  uint32_t lastSend = 0;
  uint32_t lastModeReport = 0;
  SyncRequest pending;

  for (;;) {
    if (pendingQueue) xQueueReceive(pendingQueue, &pending, 0);
    if (drainFinished(pending)) {
      if (!radioStopped && !stopNetwork()) {
        vTaskDelay(pdMS_TO_TICKS(50));
        continue;
      }
      radioStopped = true;
      if (pending.state.revision > acknowledged) {
        Serial.println("AWS acknowledgement pending, retrying saved state on next wake");
      }
      stoppedSleepId.store(pending.sleepId);
      xQueueReceive(pendingQueue, &pending, portMAX_DELAY);
      continue;
    }
    if (radioStopped) {
      connectWiFi();
      radioStopped = false;
      clockStarted = false;
      lastConnect = millis() - RETRY_MS;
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
            const char *topic = selectedMode == RowMode::Running ? ackTopic : detectionRequestTopic;
            if (!mqtt.subscribe(topic, 1)) mqtt.disconnect();
            lastModeReport = now - MODE_REPORT_MS;
          }
          lastConnect = millis();
        }
        if (mqtt.connected() && mqtt.loop()) {
          if (pendingQueue) xQueueReceive(pendingQueue, &pending, 0);
          if (drainFinished(pending)) continue;
          if (now - lastModeReport >= MODE_REPORT_MS) {
            reportMode();
            lastModeReport = now;
          }
          const RowState &state = pending.state;
          if (pendingQueue && state.revision > acknowledged &&
              (state.revision != sentRevision || millis() - lastSend >= RETRY_MS) && publish(state)) {
            sentRevision = state.revision;
            lastSend = millis();
          }
        }
      }
    } else if (mqtt.connected()) {
      tls.stop();
    }
    if (pendingQueue) xQueueReceive(pendingQueue, &pending, 0);
    if (drainFinished(pending)) continue;
    const auto currentEpoch = static_cast<uint32_t>(time(nullptr));
    if (selectedMode == RowMode::Running) processPendingPhoto(mqtt.connected(), currentEpoch);
    else processDetectionResult(mqtt.connected(), currentEpoch);
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
}

void startRowNetwork() {
  if (wifiStarted) return;
  connectWiFi();
  wifiStarted = true;
}

bool rowWifiConnected() { return WiFi.status() == WL_CONNECTED; }

bool startRowSync(RowMode mode, bool cameraReady) {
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
  if (mode == RowMode::Running) {
    pendingQueue = xQueueCreate(1, sizeof(SyncRequest));
    if (!pendingQueue) return false;
  } else if (cameraReady && mqtt.setBufferSize(512)) {
    detectionResults = xQueueCreate(1, sizeof(DetectionResult));
  }
  testCameraReady = mode == RowMode::Test && detectionResults;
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
  if (selectedMode == RowMode::Test) return false;
  if (!pendingQueue) {
    // Wi-Fi can already be running when allocation of the sync worker fails.
    if (!wifiStarted) return true;
    if (!stopNetwork()) return false;
    wifiStarted = false;
    return true;
  }
  if (!latest.sleepId) {
    if (++nextSleepId == 0) ++nextSleepId;
    latest.sleepId = nextSleepId;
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
  if (!pendingQueue && !detectionResults) return 0;
  const time_t epoch = time(nullptr);
  return epoch >= EARLIEST_VALID_TIME ? static_cast<uint32_t>(epoch) : 0;
}

void offerRowPhoto(const RowPhoto &photo) {
  const uint32_t now = millis();
  RowPhoto discarded = photo;
  portENTER_CRITICAL(&photoLock);
  const bool queued = pendingQueue && photo.supersedes(pendingPhoto, now);
  if (queued) {
    discarded = pendingPhoto;
    pendingPhoto = photo;
  }
  portEXIT_CRITICAL(&photoLock);
  if (queued) resumeRowSync();
  free(discarded.jpeg);
}

void offerDetectionResult(const DetectionResult &result) {
  if (detectionResults && xQueueSend(detectionResults, &result, 0) == pdTRUE) return;
  free(result.photo.jpeg);
}
#else
void startRowNetwork() {}
bool rowWifiConnected() { return false; }
bool startRowSync(RowMode, bool) { return false; }
void offerSnapshot(const RowState &) {}
bool prepareRowSyncForSleep() { return true; }
void resumeRowSync() {}
uint32_t rowPhotoTime() { return 0; }
void offerRowPhoto(const RowPhoto &photo) { free(photo.jpeg); }
void offerDetectionResult(const DetectionResult &result) { free(result.photo.jpeg); }
#endif
