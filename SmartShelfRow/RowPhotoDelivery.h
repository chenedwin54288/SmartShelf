#pragma once

#include "RowPhoto.h"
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
  uint32_t attempts() const { return attempts_; }
  bool due(uint32_t now) const {
    return active() && (!attempts_ || now - lastAttempt_ >= PHOTO_RETRY_MS);
  }

  void recordAttempt(uint32_t now) {
    if (attempts_ < UINT32_MAX) ++attempts_;
    lastAttempt_ = now;
  }

  bool matchesAck(const uint8_t *payload, size_t length, bool sharedAck) const {
    if (!active() || !attempts_ || !payload) return false;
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
    attempts_ = 0;
    lastAttempt_ = 0;
  }

 private:
  uint32_t lastAttempt_ = 0;
  uint32_t attempts_ = 0;
};
