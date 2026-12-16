#include "RowSync.h"
#include <cstdlib>

#if __has_include("secrets.h")
#include "RowNetworkConfig.h"
#include "RowNetworkTiming.h"
#include "RowPhotoDelivery.h"
#include "RowVision.h"
#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <atomic>
#include <cstring>
#include <time.h>
#include "esp_netif.h"
#include "esp_random.h"
#include "secrets.h"

// Enable during rollout to use the already authorized inventory ACK topic.
#ifndef SMARTSHELF_SHARED_PHOTO_ACK
#define SMARTSHELF_SHARED_PHOTO_ACK 0
#endif
#ifndef SMARTSHELF_IPHONE_STATIC
#define SMARTSHELF_IPHONE_STATIC 0
#endif

namespace {
namespace timing = RowNetworkTiming;
constexpr uint32_t RETRY_MS = 5000;
constexpr bool STATIC_IP = SMARTSHELF_IPHONE_STATIC != 0;
constexpr uint32_t CLOCK_RETRY_MS = 30000;
constexpr bool SHARED_PHOTO_ACK = SMARTSHELF_SHARED_PHOTO_ACK != 0;
constexpr uint32_t MODE_REPORT_MS = 30000;
constexpr time_t EARLIEST_VALID_TIME = 1704067200;
constexpr bool validRowId(const char (&id)[6]) {
  return id[0] == 'r' && id[1] == 'o' && id[2] == 'w' && id[3] == '-' &&
         id[4] >= '1' && id[4] <= '3' && id[5] == '\0';
}
static_assert(validRowId(ROW_ID), "ROW_ID must be row-1, row-2 or row-3");
constexpr uint8_t HOTSPOT_HOST = RowNetwork::hotspotHost(ROW_ID);
static_assert(!STATIC_IP || HOTSPOT_HOST, "Only row-1 and row-2 have fixed hotspot addresses");

// The sketch owns the latest request and sends the entire snapshot with each
// sleep command, so a sleep command cannot displace an inventory update.
struct SyncRequest {
  RowState state;
  uint32_t sleepId = 0;
  uint32_t queuedAt = 0;
};
SyncRequest latest;
uint32_t nextSleepId = 0;
std::atomic<uint32_t> stoppedSleepId{0};
QueueHandle_t pendingQueue = nullptr;
QueueHandle_t detectionResults = nullptr;
timing::TimedClient tls;
PubSubClient mqtt(tls);
char eventsTopic[40];
char ackTopic[40];
uint32_t acknowledged = 0;
uint32_t sentRevision = 0;
RowAckTiming inventoryTiming;
RowMode selectedMode = RowMode::Running;
bool wifiStarted = false;
bool wifiConfigured = false;
uint32_t lastWifiRetry = 0;
bool syncStarted = false;
bool testCameraReady = false;
char bootId[DETECTION_ID_SIZE];
char modeTopic[40];
char detectionRequestTopic[40];
char detectionResultTopic[40];
uint32_t lastDetectionSequence = 0;

constexpr size_t PHOTO_CHUNK_BYTES = 4096;
char photosTopic[40];
char photoAckTopic[40];
// The sketch transfers ownership to the network task through this queue.
// Separate slots keep a second alert from overwriting a photo awaiting ACK.
QueueHandle_t photosWaiting = nullptr;
RowPhotoDelivery deliveries[3];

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
    if (deadline != UINT32_MAX) {
      const uint32_t epoch = time(nullptr);
      if (epoch >= deadline || !photo.freshForTest(epoch)) return false;
    }
    if (mqtt.write(photo.jpeg + offset, count) != count) return false;
    offset += count;
  }
  return mqtt.endPublish() != 0;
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

bool photosPending() {
  if (photosWaiting && uxQueueMessagesWaiting(photosWaiting)) return true;
  for (const auto &delivery : deliveries) if (delivery.active()) return true;
  return false;
}

void processPendingPhotos(bool connected, uint32_t epoch) {
  // Rotate after each write, including a failed write or a slow reconnect.
  // Otherwise a single unacknowledged image could starve the other slots.
  constexpr size_t slots = sizeof(deliveries) / sizeof(deliveries[0]);
  static size_t nextSlot = 0;
  for (size_t i = 0; i < slots; ++i) {
    const size_t index = (nextSlot + i) % slots;
    auto &delivery = deliveries[index];
    const uint32_t now = millis();
    if (!delivery.active()) {
      RowPhoto next;
      if (xQueueReceive(photosWaiting, &next, 0) != pdTRUE) continue;
      char id[DETECTION_ID_SIZE];
      makeId(id);
      delivery.begin(next, id);
      Serial.printf("Photo queued %s | revision %lu | %u bytes | alert %s\n", id,
                    static_cast<unsigned long>(delivery.photo.revision),
                    static_cast<unsigned>(delivery.photo.jpegSize), alertName(delivery.photo.alert));
    }
    if (!connected || epoch < EARLIEST_VALID_TIME || !delivery.due(now)) continue;
    if (!delivery.photo.stampForUpload(epoch, now)) continue;
    char metadata[512];
    const size_t length = formatPhotoMetadata(delivery.photo, delivery.id, metadata,
                                              sizeof(metadata), SHARED_PHOTO_ACK);
    delivery.recordAttempt(now);
    nextSlot = (index + 1) % slots;
    Serial.printf("Photo attempt %lu | %s\n",
                  static_cast<unsigned long>(delivery.attempts()), delivery.id);
    if (!length || !publishJpeg(photosTopic, metadata, length, delivery.photo)) {
      // A partial MQTT packet cannot be resumed. Keep the JPEG for reconnect.
      Serial.printf("Photo write failed %s\n", delivery.id);
      tls.stop();
    }
    // Give mqtt.loop() a chance to receive receipts between large writes.
    return;
  }
}

void receivePhotoAck(const uint8_t *payload, unsigned int length) {
  for (auto &delivery : deliveries) {
    if (!delivery.matchesAck(payload, length, SHARED_PHOTO_ACK)) continue;
    const uint32_t now = millis();
    Serial.printf("Photo ACK %s | revision %lu | %u bytes\n", delivery.id,
                  static_cast<unsigned long>(delivery.photo.revision),
                  static_cast<unsigned>(delivery.photo.jpegSize));
    Serial.printf("TIMING t=%lu ms photo ACK | revision=%lu capture_to_ack=%lu "
                  "first_send_to_ack=%lu latest_send_to_ack=%lu ms | attempts=%lu\n",
                  (unsigned long)now, (unsigned long)delivery.photo.revision,
                  (unsigned long)(now - delivery.photo.capturedAtMs),
                  (unsigned long)delivery.timing().sinceFirst(now),
                  (unsigned long)delivery.timing().sinceLatest(now),
                  (unsigned long)delivery.attempts());
    delivery.clear();
    return;
  }
}

void receiveAck(char *topic, uint8_t *payload, unsigned int length) {
  if (strcmp(topic, ackTopic) != 0 || length == 0 || length > 10) return;
  uint64_t revision = 0;
  for (unsigned i = 0; i < length; ++i) {
    if (payload[i] < '0' || payload[i] > '9') return;
    revision = revision * 10 + payload[i] - '0';
  }
  if (revision == sentRevision && revision > acknowledged) {
    const uint32_t now = millis();
    acknowledged = revision;
    Serial.printf("Inventory ACK %lu\n", static_cast<unsigned long>(acknowledged));
    Serial.printf("TIMING t=%lu ms inventory ACK | revision=%lu first_send_to_ack=%lu "
                  "latest_send_to_ack=%lu ms | attempts=%lu\n", (unsigned long)now,
                  (unsigned long)acknowledged, (unsigned long)inventoryTiming.sinceFirst(now),
                  (unsigned long)inventoryTiming.sinceLatest(now), (unsigned long)inventoryTiming.attempts);
  }
}

void receiveMessage(char *topic, uint8_t *payload, unsigned int length) {
  if (selectedMode == RowMode::Running) {
    if (!strcmp(topic, photoAckTopic) && (!SHARED_PHOTO_ACK || length > 10)) {
      receivePhotoAck(payload, length);
    } else {
      receiveAck(topic, payload, length);
    }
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
  timing::post(timing::Kind::Begin);
  lastWifiRetry = millis();
  timing::join.finished(lastWifiRetry);
  wifiConfigured = false;
  if (!WiFi.mode(WIFI_STA)) return;
  WiFi.setAutoReconnect(!STATIC_IP);
  if (STATIC_IP) {
    const IPAddress address(172, 20, 10, HOTSPOT_HOST);
    const IPAddress gateway(172, 20, 10, 1);
    const IPAddress mask(255, 255, 255, 240);
    // The iPhone provides DNS. Reapply after every radio restart and deep sleep.
    if (!WiFi.config(address, gateway, mask, gateway)) {
      Serial.println("AWS static IP setup failed, retrying without DHCP");
      WiFi.mode(WIFI_OFF);
      return;
    }
  }
  if (STATIC_IP) {
    // WiFi.config already started STA. connect() reports whether the driver
    // accepted this request, independent of the previous join's status.
    wifiConfigured = WiFi.STA.connect(WIFI_SSID, WIFI_PASSWORD);
    if (wifiConfigured) timing::join.started(millis());
  } else {
    wifiConfigured = true;
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
}

void reportNetwork();

// Called by the boot menu until it hands the radio to the sync worker.
bool serviceWiFi(bool allowRetry) {
  const uint32_t now = millis();
  const auto status = WiFi.status();
  if (wifiConfigured && status == WL_CONNECTED && WiFi.STA.connected()) {
    lastWifiRetry = now;
    return true;
  }
  if (!allowRetry) return false;
  if (STATIC_IP && timing::join.joining) {
    if (timing::join.overdue(now)) {
      Serial.println("AWS Wi-Fi scan timed out, restarting station");
      WiFi.mode(WIFI_OFF);
      connectWiFi();
    }
    return false;
  }
  const bool waitingForIp = status == WL_IDLE_STATUS && (!STATIC_IP || WiFi.STA.connected());
  const uint32_t retryFrom = STATIC_IP ? timing::join.since : lastWifiRetry;
  if (!RowNetwork::retryDue(now, retryFrom, STATIC_IP, waitingForIp, timing::link.associated)) return false;
  if (STATIC_IP && wifiConfigured) reportNetwork();
  Serial.printf("TIMING t=%lu ms %s Wi-Fi retry | status=%d interval=%lu elapsed=%lu ms\n",
                (unsigned long)now, ROW_ID, int(status),
                (unsigned long)RowNetwork::retryMs(STATIC_IP, waitingForIp),
                (unsigned long)(now - retryFrom));
  lastWifiRetry = now;
  if (!wifiConfigured || status == WL_STOPPED || (STATIC_IP && waitingForIp)) {
    if (STATIC_IP && waitingForIp) WiFi.mode(WIFI_OFF);
    connectWiFi();
  } else {
    if (waitingForIp) WiFi.disconnect();
    const bool accepted = WiFi.reconnect();
    if (STATIC_IP) {
      if (accepted) timing::join.started(millis());
      else timing::join.finished(millis());
    }
  }
  return false;
}

void reportNetwork() {
  esp_netif_dhcp_status_t dhcp{};
  auto *netif = WiFi.STA.netif();
  const bool known = netif && esp_netif_dhcpc_get_status(netif, &dhcp) == ESP_OK;
  Serial.printf("TIMING t=%lu ms %s IP=%s DHCP=%s Wi-Fi_retry=%lu ms\n",
                (unsigned long)millis(), ROW_ID, WiFi.localIP().toString().c_str(),
                !known ? "unknown" : dhcp == ESP_NETIF_DHCP_STOPPED ? "off" : "on",
                (unsigned long)RowNetwork::retryMs(STATIC_IP, false));
}

bool drainFinished(const SyncRequest &request) {
  if (!request.sleepId) return false;
  return rowDrainFinished(request.state.revision, acknowledged, photosPending());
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
  bool clockReady = false;
  bool reusedClock = false;
  bool radioStopped = false;
  uint32_t lastWaitLog = millis();
  uint32_t lastClockStart = 0;
  uint32_t lastConnect = millis() - RETRY_MS;
  uint32_t lastSend = 0;
  uint32_t attemptedRevision = 0;
  uint32_t lastModeReport = 0;
  uint32_t connectAttempts = 0;
  uint32_t lastConnectEnd = 0;
  SyncRequest pending;

  for (;;) {
    timing::poll();
    if (pendingQueue) xQueueReceive(pendingQueue, &pending, 0);
    if (drainFinished(pending)) {
      if (!radioStopped && !stopNetwork()) {
        vTaskDelay(pdMS_TO_TICKS(50));
        continue;
      }
      radioStopped = true;
      stoppedSleepId.store(pending.sleepId);
      xQueueReceive(pendingQueue, &pending, portMAX_DELAY);
      continue;
    }
    if (radioStopped) {
      connectWiFi();
      radioStopped = false;
      clockStarted = false;
      connectAttempts = 0;
      lastConnect = millis() - RETRY_MS;
    }

    const uint32_t now = millis();
    const time_t epoch = time(nullptr);
    if (serviceWiFi(STATIC_IP || selectedMode == RowMode::Running)) {
      if (!clockStarted || (selectedMode == RowMode::Running && epoch < EARLIEST_VALID_TIME &&
                            now - lastClockStart >= CLOCK_RETRY_MS)) {
        if (!clockStarted) {
          reportNetwork();
          timing::clockStart = now;
          clockReady = false;
          reusedClock = epoch >= EARLIEST_VALID_TIME;
        }
        if (clockStarted) Serial.println("AWS waiting for clock sync, retrying NTP");
        configTime(0, 0, "pool.ntp.org", "time.nist.gov");
        clockStarted = true;
        lastClockStart = now;
      }
      if (epoch >= EARLIEST_VALID_TIME) {
        if (!clockReady) {
          clockReady = true;
          timing::clockWait = now - timing::clockStart;
          Serial.printf("TIMING t=%lu ms clock %s | clock_wait=%lu ms\n", (unsigned long)now,
                        reusedClock ? "already valid" : "became valid",
                        (unsigned long)timing::clockWait);
        }
        if (!mqtt.connected() && now - lastConnect >= RETRY_MS) {
          const uint32_t start = millis();
          if (connectAttempts) {
            Serial.printf("TIMING t=%lu ms connection retry | since_previous=%lu ms\n",
                          (unsigned long)start, (unsigned long)(start - lastConnectEnd));
          }
          tls.beginAttempt(millis());
          const bool connected = mqtt.connect(ROW_ID);
          lastConnectEnd = millis();
          timing::poll();
          tls.report(lastConnectEnd, ++connectAttempts, connected);
          reportNetwork();
          if (connected) {
            const char *topic = selectedMode == RowMode::Running ? ackTopic : detectionRequestTopic;
            const uint32_t subscribing = millis();
            if (!mqtt.subscribe(topic, 1) ||
                (selectedMode == RowMode::Running && !SHARED_PHOTO_ACK &&
                 !mqtt.subscribe(photoAckTopic, 1))) {
              Serial.println("AWS MQTT subscription failed, reconnecting");
              mqtt.disconnect();
            } else {
              const uint32_t subscribed = millis();
              Serial.printf("TIMING t=%lu ms MQTT subscribe write=%lu ms\n",
                            (unsigned long)subscribed, (unsigned long)(subscribed - subscribing));
            }
            lastModeReport = now - MODE_REPORT_MS;
          } else if (selectedMode == RowMode::Running) {
            Serial.printf("AWS MQTT connect failed (%d), retrying\n", mqtt.state());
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
              (state.revision != attemptedRevision || millis() - lastSend >= RETRY_MS)) {
            attemptedRevision = state.revision;
            Serial.printf("Inventory attempt | revision %lu\n", static_cast<unsigned long>(state.revision));
            const uint32_t sendAt = millis();
            const bool sent = publish(state);
            Serial.printf("TIMING t=%lu ms inventory send | revision=%lu queued_at=%lu "
                          "queue_to_send=%lu write=%lu ms | %s\n", (unsigned long)sendAt,
                          (unsigned long)state.revision, (unsigned long)pending.queuedAt,
                          (unsigned long)(sendAt - pending.queuedAt),
                          (unsigned long)(millis() - sendAt), sent ? "sent" : "failed");
            if (sent) {
              if (sentRevision != state.revision) inventoryTiming = {};
              inventoryTiming.sent(sendAt);
              sentRevision = state.revision;
            } else {
              Serial.println("Inventory write failed, reconnecting");
              tls.stop();
            }
            lastSend = millis();
          }
        }
      } else if (now - lastWaitLog >= 5000) {
        Serial.printf("TIMING t=%lu ms waiting for clock | elapsed=%lu ms\n",
                      (unsigned long)now, (unsigned long)(now - timing::clockStart));
        lastWaitLog = now;
      }
    } else {
      if (mqtt.connected()) tls.stop();
      clockStarted = false;
      if (now - lastWaitLog >= 5000) {
        Serial.printf("TIMING t=%lu ms waiting for %s | Wi-Fi status=%d\n",
                      (unsigned long)now, timing::link.hasLink ? "IP" : "Wi-Fi", int(WiFi.status()));
        lastWaitLog = now;
      }
    }
    if (pendingQueue) xQueueReceive(pendingQueue, &pending, 0);
    if (drainFinished(pending)) continue;
    const auto currentEpoch = static_cast<uint32_t>(time(nullptr));
    if (selectedMode == RowMode::Running) processPendingPhotos(mqtt.connected(), currentEpoch);
    else processDetectionResult(mqtt.connected(), currentEpoch);
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
}

void startRowNetwork() {
  if (wifiStarted) return;
  timing::install();
  connectWiFi();
  wifiStarted = true;
}

bool pollStartupWiFi() {
  if (!STATIC_IP) return WiFi.status() == WL_CONNECTED;
  timing::poll();
  return serviceWiFi(true);
}

bool startRowSync(RowMode mode, bool cameraReady) {
  if (syncStarted) return mode == selectedMode;
  startRowNetwork();
  selectedMode = mode;
  makeId(bootId);
  snprintf(eventsTopic, sizeof(eventsTopic), "smartshelf/%s/events", ROW_ID);
  snprintf(ackTopic, sizeof(ackTopic), "smartshelf/%s/ack", ROW_ID);
  snprintf(photosTopic, sizeof(photosTopic), "smartshelf/%s/photos", ROW_ID);
  snprintf(photoAckTopic, sizeof(photoAckTopic), "smartshelf/%s/%s", ROW_ID,
           SHARED_PHOTO_ACK ? "ack" : "photo-ack");
  snprintf(modeTopic, sizeof(modeTopic), "smartshelf/%s/mode", ROW_ID);
  snprintf(detectionRequestTopic, sizeof(detectionRequestTopic), "smartshelf/%s/detect/request", ROW_ID);
  snprintf(detectionResultTopic, sizeof(detectionResultTopic), "smartshelf/%s/detect/result", ROW_ID);
  if (mode == RowMode::Running) {
    photosWaiting = xQueueCreate(3, sizeof(RowPhoto));
    if (!photosWaiting) return false;
    pendingQueue = xQueueCreate(1, sizeof(SyncRequest));
    if (!pendingQueue) {
      vQueueDelete(photosWaiting);
      photosWaiting = nullptr;
      return false;
    }
  } else if (cameraReady && mqtt.setBufferSize(512)) {
    detectionResults = xQueueCreate(1, sizeof(DetectionResult));
  }
  testCameraReady = mode == RowMode::Test && detectionResults;
  if (xTaskCreate(syncTask, "shelf-sync", 8192, nullptr, 1, nullptr) == pdPASS) {
    syncStarted = true;
    return true;
  }
  if (pendingQueue) vQueueDelete(pendingQueue);
  if (photosWaiting) vQueueDelete(photosWaiting);
  photosWaiting = nullptr;
  if (detectionResults) vQueueDelete(detectionResults);
  pendingQueue = nullptr;
  detectionResults = nullptr;
  return false;
}

void offerSnapshot(const RowState &state) {
  if (!pendingQueue || state.revision <= latest.state.revision) return;
  latest.state = state;
  latest.queuedAt = millis();
  latest.sleepId = 0;
  xQueueOverwrite(pendingQueue, &latest);
}

bool prepareRowSyncForSleep() {
  // A failed sync worker cannot confirm delivery in an AWS-enabled build.
  if (selectedMode == RowMode::Test || !pendingQueue) return false;
  if (!latest.sleepId) {
    if (++nextSleepId == 0) ++nextSleepId;
    latest.sleepId = nextSleepId;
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
  if (photosWaiting && photo.reasons &&
      xQueueSend(photosWaiting, &photo, 0) == pdTRUE) {
    resumeRowSync();
    return;
  }
  Serial.println("Photo dropped. Queue full or unavailable.");
  free(photo.jpeg);
}

void offerDetectionResult(const DetectionResult &result) {
  if (detectionResults && xQueueSend(detectionResults, &result, 0) == pdTRUE) return;
  free(result.photo.jpeg);
}
#else
void startRowNetwork() {}
bool pollStartupWiFi() { return false; }
bool startRowSync(RowMode, bool) { return false; }
void offerSnapshot(const RowState &) {}
bool prepareRowSyncForSleep() { return true; }
void resumeRowSync() {}
uint32_t rowPhotoTime() { return 0; }
void offerRowPhoto(const RowPhoto &photo) { free(photo.jpeg); }
void offerDetectionResult(const DetectionResult &result) { free(result.photo.jpeg); }
#endif
