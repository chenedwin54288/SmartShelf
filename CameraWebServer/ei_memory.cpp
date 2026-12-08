#include "sdkconfig.h"
#include "esp_heap_caps.h"
#include "edge-impulse-sdk/porting/ei_classifier_porting.h"

#if defined(CONFIG_IDF_TARGET_ESP32S3)
// Override the SDK's weak hook. ESP-NN's S3 scratch buffers require
// 16-byte alignment, including buffers allocated outside the tensor arena.
// The SDK's ESP-IDF >= 5 path uses heap_caps_calloc without that guarantee.
// See https://github.com/espressif/esp-nn/issues/7
// Keep large allocations, including the model arena, in PSRAM.
void *ei_calloc(size_t nitems, size_t size) {
  if (size && nitems > SIZE_MAX / size) return nullptr;
  const uint32_t caps = nitems * size >= 64 * 1024
                            ? MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
                            : MALLOC_CAP_DEFAULT;
  return heap_caps_aligned_calloc(16, nitems, size, caps);
}
#endif
