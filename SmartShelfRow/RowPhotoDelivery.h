#pragma once

#include "RowPhoto.h"
#include "RowTiming.h"
#include <cstdlib>
#include <cstring>

// Running-mode photos and the inventory revision have independent receipts.
// A pending JPEG lives in RAM, so elapsed time alone must never permit sleep.
constexpr uint32_t PHOTO_RETRY_MS = 3000;

inline bool rowDrainFinished(uint32_t revision, uint32_t acknowledged, bool photoPending) {
  return revision == acknowledged && !photoPending;
}

// Owned exclusively by the MQTT task, including the PubSubClient callback.
// One capture keeps its ID, timestamp and JPEG through every reconnect.
class RowPhotoDelivery {
 public:
  RowPhoto photo;
  char id[33] = {};

  RowPhotoDelivery() = default;
  RowPhotoDelivery(const RowPhotoDelivery &) = delete;
  RowPhotoDelivery &operator=(const RowPhotoDelivery &) = delete;
  ~RowPhotoDelivery() { clear(); }

  void begin(RowPhoto &source, const char (&captureId)[33]) {
    clear();
    photo = source;
    source = {};
    memcpy(id, captureId, sizeof(id));
  }

  bool active() const { return id[0] != '\0'; }
  uint32_t attempts() const { return timing_.attempts; }
  const RowAckTiming &timing() const { return timing_; }
  bool due(uint32_t now) const {
    return active() && (!attempts() || timing_.sinceLatest(now) >= PHOTO_RETRY_MS);
  }

  void recordAttempt(uint32_t now) {
    timing_.sent(now);
  }

  bool matchesAck(const uint8_t *payload, size_t length, bool sharedAck) const {
    if (!active() || !attempts() || !payload) return false;
    constexpr char prefix[] = "photo:";
    const size_t skip = sharedAck ? sizeof(prefix) - 1 : 0;
    return length == skip + sizeof(id) - 1 &&
           (!sharedAck || !memcmp(payload, prefix, skip)) &&
           !memcmp(payload + skip, id, sizeof(id) - 1);
  }

  void clear() {
    free(photo.jpeg);
    photo = {};
    id[0] = '\0';
    timing_ = {};
  }

 private:
  RowAckTiming timing_;
};
