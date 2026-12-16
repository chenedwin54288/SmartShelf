#pragma once

#include "RowPhoto.h"
#include <cstdlib>
#include <cstring>

// Running-mode photos and the inventory revision have independent receipts.
// A stuck radio must not keep an otherwise idle shelf awake indefinitely.
constexpr uint32_t ROW_DRAIN_MS = 15000;
constexpr uint32_t PHOTO_RETRY_MS = 3000;
constexpr uint8_t PHOTO_MAX_ATTEMPTS = 4;

inline bool rowDrainFinished(uint32_t elapsed, uint32_t revision, uint32_t acknowledged,
                             bool photoPending) {
  return elapsed >= ROW_DRAIN_MS || (revision <= acknowledged && !photoPending);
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
  uint8_t attempts() const { return attempts_; }
  // A busy shelf can keep cancelling sleep. Give the final attempt six
  // seconds for its receipt, then make room for a more recent alert.
  bool expired(uint32_t now) const {
    return active() && (!photo.freshSinceCapture(now) ||
                        (attempts_ >= PHOTO_MAX_ATTEMPTS && now - lastAttempt_ >= 6000));
  }
  bool due(uint32_t now) const {
    return active() && photo.freshSinceCapture(now) && attempts_ < PHOTO_MAX_ATTEMPTS &&
           (!attempts_ || now - lastAttempt_ >= PHOTO_RETRY_MS);
  }

  void recordAttempt(uint32_t now) {
    ++attempts_;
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
  uint8_t attempts_ = 0;
};
