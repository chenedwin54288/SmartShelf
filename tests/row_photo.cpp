#include "../SmartShelfRow/RowPhoto.h"
#include "../SmartShelfRow/RowPhotoDelivery.h"

#include <cassert>
#include <cstring>

namespace {
RowState assigned(uint8_t count, Alert alert = Alert::None) {
  RowState row;
  std::strcpy(row.product, "cake");
  row.count = count;
  row.alert = alert;
  return row;
}

void selectsOnlyFinalChecks() {
  RowPhotoSelector selector;
  const auto full = assigned(2);
  const auto low = assigned(1);
  const auto misplaced = assigned(2, Alert::Misplaced);
  const auto review = assigned(2, Alert::ReviewRequired);

  assert(selector.select(CaptureOutcome::Registration, {}, low, PhotoError::None, 100) == PhotoLowStock);
  assert(selector.select(CaptureOutcome::Verification, full, full, PhotoError::None, 200) == 0);
  assert(selector.select(CaptureOutcome::Verification, full, full, PhotoError::None, 29000) == 0);
  assert(selector.select(CaptureOutcome::Verification, low, full, PhotoError::None, 29500) == 0);
  assert(selector.select(CaptureOutcome::Discarded, full, misplaced, PhotoError::Capture, 30000) == 0);
  assert(selector.select(CaptureOutcome::RetryPending, full, review, PhotoError::Capture, 30100) == 0);
  assert(selector.select(CaptureOutcome::Verification, full, review, PhotoError::Capture, 30200) ==
         (PhotoReviewRequired | PhotoCameraError));
  assert(selector.select(CaptureOutcome::Verification, review, review, PhotoError::Capture, 30300) == 0);
  assert(selector.select(CaptureOutcome::Verification, full, full, PhotoError::Memory, 30350) == 0);
  assert(selector.select(CaptureOutcome::Verification, review, misplaced, PhotoError::None, 30400) == PhotoMisplaced);
  assert(selector.select(CaptureOutcome::Verification, misplaced, low, PhotoError::None, 30500) == PhotoLowStock);
  assert(selector.select(CaptureOutcome::Verification, low, assigned(0), PhotoError::None, 30600) == 0);
}

void retainsAlertsWhileAwaitingClockSync() {
  const uint32_t epoch = 1700000000;
  const uint32_t now = 180000;
  RowPhoto alert;
  alert.capturedAtMs = 0;
  alert.reasons = PhotoReviewRequired;
  // The clock may take longer than the former two-minute photo limit to sync.
  assert(!alert.stampForUpload(0, 1000));
  assert(!alert.stampForUpload(0, now));
  assert(alert.capturedAt == 0);
  assert(alert.stampForUpload(epoch, now));
  assert(alert.capturedAt == epoch - 180);
  // Test requests still expire even though Running mode holds the same JPEG.
  assert(alert.freshForTest(alert.capturedAt + 119));
  assert(!alert.freshForTest(alert.capturedAt + 120));
  assert(!alert.stampForUpload(0, now + 1000));
  assert(alert.stampForUpload(epoch + 3600, now + 3600000));
  assert(alert.capturedAt == epoch - 180);

  RowPhoto clockWrapped;
  clockWrapped.reasons = PhotoLowStock;
  clockWrapped.capturedAtMs = UINT32_MAX - 1499;
  assert(clockWrapped.stampForUpload(epoch, 500));
  assert(clockWrapped.capturedAt == epoch - 2);
}

void confirmsOnlyTheMatchingCapture() {
  const char id[] = "0123456789abcdef0123456789abcdef";
  RowPhoto image;
  image.reasons = PhotoMisplaced;
  image.capturedAtMs = 10;
  image.jpeg = static_cast<uint8_t *>(malloc(8));
  image.jpegSize = 8;
  auto *original = image.jpeg;
  assert(original);
  RowPhotoDelivery delivery;
  delivery.begin(image, id);
  assert(!image.jpeg && delivery.photo.jpeg == original);
  auto matches = [&](const char *payload, bool shared) {
    return delivery.matchesAck(reinterpret_cast<const uint8_t *>(payload), strlen(payload), shared);
  };
  assert(!matches(id, false));
  delivery.recordAttempt(10);
  assert(!matches("717", true));
  assert(!matches("0123456789abcdef0123456789abcdee", false));
  assert(!matches("0123456789abcdef0123456789abcdef\n", false));
  assert(!matches("photo:0123456789abcdef0123456789abcdee", true));
  assert(!matches("photo:0123456789abcdef0123456789abcdef", false));
  assert(!matches(id, true));
  assert(matches(id, false));
  assert(matches("photo:0123456789abcdef0123456789abcdef", true));
  delivery.clear();
  assert(!delivery.active() && !delivery.photo.jpeg && !delivery.due(9999));
  assert(!matches(id, false));
}

void retriesUntilMatchingAckAcrossTimerWrap() {
  const char id[] = "0123456789abcdef0123456789abcdef";
  RowPhotoDelivery delivery;
  RowPhoto image;
  image.reasons = PhotoMisplaced;
  const uint32_t start = UINT32_MAX - 500;
  image.capturedAtMs = start;
  delivery.begin(image, id);
  // Repeated failures cross the old attempt limit, age limit and 8-bit counter.
  for (uint32_t i = 0; i < 300; ++i) {
    const uint32_t elapsed = i * PHOTO_RETRY_MS;
    const uint32_t now = start + elapsed;
    assert(delivery.due(now));
    assert(delivery.photo.stampForUpload(1765500000 + elapsed / 1000, now));
    assert(delivery.photo.capturedAt == 1765500000);
    delivery.recordAttempt(now);
    assert(delivery.attempts() == i + 1);
    assert(delivery.timing().sinceFirst(now + 298) == elapsed + 298);
    assert(delivery.timing().sinceLatest(now + 298) == 298);
    assert(!delivery.due(now));
    assert(!delivery.due(now + PHOTO_RETRY_MS - 1));
    assert(!rowDrainFinished(8, 8, delivery.active()));
  }
  assert(delivery.matchesAck(reinterpret_cast<const uint8_t *>(id), strlen(id), false));
  delivery.clear();
  assert(!delivery.attempts());
  assert(!delivery.timing().first && !delivery.timing().latest);
  assert(!delivery.due(start + 300 * PHOTO_RETRY_MS));
  assert(rowDrainFinished(8, 8, delivery.active()));
}

void separatesWifiFromAddressWait() {
  RowLinkTiming link;
  const uint32_t start = UINT32_MAX - 100;
  link.begin(start);
  link.connected(start + 150);
  assert(link.hasLink && !link.hasIp);
  link.gotIp(start + 20250);
  assert(link.hasIp && link.associationMs() == 150 && link.addressMs() == 20100);
  link.disconnected(start + 20700);
  assert(!link.hasIp && !link.hasLink);
  link.disconnected(start + 20850);
  link.connected(start + 21100);
  assert(!link.hasIp);
  link.gotIp(start + 21125);
  assert(link.associationMs() == 400 && link.addressMs() == 25);
  link.begin(30000);
  assert(!link.hasIp && !link.hasLink);
}

void sleepRequiresBothReceipts() {
  assert(!rowDrainFinished(8, 7, true));
  assert(!rowDrainFinished(8, 7, false));
  assert(!rowDrainFinished(8, 9, false));
  assert(!rowDrainFinished(8, 8, true));
  assert(rowDrainFinished(8, 8, false));
  assert(!rowDrainFinished(9, 8, false));
}

void framesWireMetadata() {
  const char id[] = "0123456789abcdef0123456789abcdef";
  RowPhoto photo;
  photo.capturedAt = 1700000000;
  photo.revision = 42;
  photo.alert = Alert::Misplaced;
  photo.reasons = PhotoMisplaced | PhotoLowStock;
  photo.jpegSize = PHOTO_JPEG_LIMIT;
  char metadata[512];
  size_t length = formatPhotoMetadata(photo, id, metadata, sizeof(metadata));
  assert(length && metadata[length - 1] == '\n');
  assert(std::strstr(metadata, "\"reasons\":[\"misplaced\",\"low_stock\"]"));
  assert(std::strstr(metadata, "\"jpeg_bytes\":57344"));

  photo.reasons = PhotoCameraError;
  photo.error = PhotoError::Capture;
  photo.jpegSize = 0;
  length = formatPhotoMetadata(photo, id, metadata, sizeof(metadata));
  assert(length && metadata[length - 1] == '\n');
  assert(std::strstr(metadata, "\"jpeg_bytes\":0,\"error\":\"camera_capture\""));
  assert(!formatPhotoMetadata(photo, id, metadata, 8));
}
}

int main() {
  separatesWifiFromAddressWait();
  confirmsOnlyTheMatchingCapture();
  retriesUntilMatchingAckAcrossTimerWrap();
  sleepRequiresBothReceipts();
  selectsOnlyFinalChecks();
  retainsAlertsWhileAwaitingClockSync();
  framesWireMetadata();
}
