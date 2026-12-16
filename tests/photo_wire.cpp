// Simulate repeated missed receipts, then check the Lambda reply on stdin.
#include "../SmartShelfRow/RowPhotoDelivery.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char **argv) {
  if (argc < 3) return 1;
  const bool shared = !std::strcmp(argv[1], "shared");
  RowController row;
  row.restore({"fisherman", 25.0f, 0, Alert::None, 41});
  row.resumeFromSleep(0);
  for (uint32_t t = 0; t <= ROW_SETTLE_MS; t += 100) row.sampleWeight(25, t);

  const auto before = row.state();
  const auto token = row.requestCapture(ROW_SETTLE_MS);
  const auto outcome = row.finishCapture(token, {true, 1, {"cake"}}, ROW_SETTLE_MS);
  RowPhoto photo;
  photo.reasons = RowPhotoSelector().select(outcome, before, row.state(), photo.error, ROW_SETTLE_MS);
  photo.revision = row.state().revision;
  photo.alert = row.state().alert;
  photo.capturedAtMs = ROW_SETTLE_MS;
  constexpr uint8_t jpeg[] = {0xff, 0xd8, 0x00, 0x0a, 0xff, 0xd9};
  photo.jpeg = static_cast<uint8_t *>(std::malloc(sizeof(jpeg)));
  if (!photo.jpeg) return 1;
  std::memcpy(photo.jpeg, jpeg, sizeof(jpeg));
  photo.jpegSize = sizeof(jpeg);

  // Clock sync arrives after capture. A later NTP correction must not change the key.
  RowPhotoDelivery delivery;
  delivery.begin(photo, "0123456789abcdef0123456789abcdef");
  for (int i = 2; i < argc; ++i) {
    const uint32_t seconds = std::strtoul(argv[i], nullptr, 10);
    const uint32_t now = ROW_SETTLE_MS + seconds * 1000;
    const uint32_t epoch = 1765500000 + seconds + (i > 2 ? 1 : 0);
    if (!delivery.due(now) || !delivery.photo.stampForUpload(epoch, now)) return 2;
    delivery.recordAttempt(now);
    char header[512];
    const auto len = formatPhotoMetadata(delivery.photo, delivery.id, header, sizeof(header), shared);
    if (!len) return 3;
    std::fwrite(header, 1, len, stdout);
    std::fwrite(delivery.photo.jpeg, 1, delivery.photo.jpegSize, stdout);
  }
  std::fflush(stdout);
  uint8_t ack[64];
  const auto size = std::fread(ack, 1, sizeof(ack), stdin);
  return delivery.matchesAck(ack, size, shared) ? 0 : 4;
}
