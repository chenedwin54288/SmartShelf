#include "RowVision.h"

#include "RowSync.h"
#include <Arduino.h>
#include <SmartShelf_inferencing.h>
#include "edge-impulse-sdk/dsp/image/image.hpp"
#include "driver/gpio.h"
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_rom_gpio.h"
#include "soc/gpio_sig_map.h"
#include <atomic>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <sys/time.h>

#if EI_CLASSIFIER_SENSOR != EI_CLASSIFIER_SENSOR_CAMERA || \
    EI_CLASSIFIER_OBJECT_DETECTION_LAST_LAYER != EI_CLASSIFIER_LAST_LAYER_FOMO
#error "SmartShelfRow requires an Edge Impulse FOMO camera model."
#endif

// The model's arena exceeds internal RAM. Preserve 16-byte alignment for ESP-NN.
void *ei_calloc(size_t count, size_t size) {
  if (size && count > SIZE_MAX / size) return nullptr;
  const uint32_t caps = count * size >= 64 * 1024
                            ? MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
                            : MALLOC_CAP_DEFAULT;
  return heap_caps_aligned_calloc(16, count, size, caps);
}

namespace {
constexpr gpio_num_t CAMERA_XCLK = GPIO_NUM_10;
constexpr size_t FRAME_SIDE = 240;
constexpr size_t FRAME_BYTES = FRAME_SIDE * FRAME_SIDE * 3;
constexpr size_t MODEL_SIDE = EI_CLASSIFIER_INPUT_WIDTH;
constexpr size_t MODEL_PIXELS = MODEL_SIDE * MODEL_SIDE;
static_assert(MODEL_SIDE > 0 && MODEL_SIDE <= FRAME_SIDE &&
              EI_CLASSIFIER_INPUT_HEIGHT == MODEL_SIDE,
              "The row camera requires a square model input up to 240 pixels.");

struct CaptureResult {
  uint32_t token;
  Observation observation;
  RowPhoto photo;
};

struct CaptureRequest {
  uint32_t stockToken = 0;
  DetectionRequest detection;
};

QueueHandle_t requests = nullptr;
QueueHandle_t results = nullptr;
enum class CameraState { Uninitialized, Active, Standby };
CameraState cameraState = CameraState::Uninitialized;
bool capturePending = false;
std::atomic<bool> testCapturePending{false};
uint8_t *pixels = nullptr;
// C restarts millis() on every wake. Retain only the selection history in RTC
// memory and use the synchronized system clock across sleeps. JPEGs stay in PSRAM.
RTC_DATA_ATTR RowPhotoSelector photoSelector;

uint32_t photoClockMs() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return static_cast<uint32_t>(tv.tv_sec) * 1000U + tv.tv_usec / 1000;
}

void stopCameraClock() {
  // Some ESP32-S3 camera drivers leave LCD_CAM routed to XCLK after deinit.
  esp_rom_gpio_connect_out_signal(CAMERA_XCLK, SIG_GPIO_OUT_IDX, false, false);
  gpio_set_level(CAMERA_XCLK, 0);
  gpio_set_direction(CAMERA_XCLK, GPIO_MODE_OUTPUT);
}

bool initCamera() {
  if (cameraState == CameraState::Active) return true;
  cameraState = CameraState::Uninitialized;
  if (!psramFound()) {
    Serial.println("Camera needs OPI PSRAM");
    return false;
  }
  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  // XIAO ESP32-S3 Sense camera pins.
  config.pin_d0 = 15;
  config.pin_d1 = 17;
  config.pin_d2 = 18;
  config.pin_d3 = 16;
  config.pin_d4 = 14;
  config.pin_d5 = 12;
  config.pin_d6 = 11;
  config.pin_d7 = 48;
  config.pin_xclk = CAMERA_XCLK;
  config.pin_pclk = 13;
  config.pin_vsync = 38;
  config.pin_href = 47;
  config.pin_sccb_sda = 40;
  config.pin_sccb_scl = 39;
  config.pin_pwdn = -1;
  config.pin_reset = -1;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_240X240;
  config.jpeg_quality = 20;
  config.fb_count = 1;
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;

  const esp_err_t error = esp_camera_init(&config);
  if (error == ESP_OK) {
    cameraState = CameraState::Active;
    return true;
  }
  Serial.printf("Camera init failed: 0x%x\n", static_cast<unsigned>(error));
  stopCameraClock();
  return false;
}

bool setSensorStandby(sensor_t *sensor) {
  if (!sensor || !sensor->set_reg || !sensor->get_reg) return false;
  int reg, mask;
  switch (sensor->id.PID) {
    case OV2640_PID:
      // The OV2640 driver encodes the sensor bank in the high byte.
      reg = 0x0109;  // Bank 1, COM2[4]
      mask = 1 << 4;
      break;
    case OV3660_PID:
    case OV5640_PID:
      reg = 0x3008;  // SYSTEM CTRL0[6], software power down
      mask = 1 << 6;
      break;
    default:
      Serial.printf("Unsupported standby sensor PID: 0x%x\n", unsigned(sensor->id.PID));
      return false;
  }
  return sensor->set_reg(sensor, reg, mask, mask) == 0 &&
         sensor->get_reg(sensor, reg, mask) == mask;
}

int getImageData(size_t offset, size_t length, float *output) {
  if (offset > MODEL_PIXELS || length > MODEL_PIXELS - offset) return -1;
  for (size_t i = 0; i < length; ++i) {
    const uint8_t *pixel = pixels + (offset + i) * 3;
    output[i] = (uint32_t(pixel[0]) << 16) | (uint32_t(pixel[1]) << 8) | pixel[2];
  }
  return 0;
}

bool decodeFrame(const camera_fb_t &frame) {
  if (frame.format != PIXFORMAT_JPEG || frame.len == 0 || frame.len > INT_MAX) return false;
  jpeg_dec_handle_t decoder;
  jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
  if (jpeg_dec_open(&config, &decoder) != JPEG_ERR_OK) return false;

  jpeg_dec_header_info_t header = {};
  jpeg_dec_io_t io = {};
  io.inbuf = frame.buf;
  io.inbuf_len = static_cast<int>(frame.len);
  io.outbuf = pixels;
  int outputSize = 0;
  const bool decoded = jpeg_dec_parse_header(decoder, &io, &header) == JPEG_ERR_OK &&
      header.width == FRAME_SIDE && header.height == FRAME_SIDE &&
      jpeg_dec_get_outbuf_len(decoder, &outputSize) == JPEG_ERR_OK &&
      outputSize == static_cast<int>(FRAME_BYTES) && jpeg_dec_process(decoder, &io) == JPEG_ERR_OK;
  jpeg_dec_close(decoder);
  return decoded;
}

camera_fb_t *freshFrame() {
  // With one buffer, the queued image may predate the weight or button trigger.
  camera_fb_t *frame = esp_camera_fb_get();
  if (!frame) return nullptr;
  esp_camera_fb_return(frame);
  return esp_camera_fb_get();
}

void copyPhoto(const camera_fb_t &frame, RowPhoto &photo) {
  if (!photo.capturedAt || frame.format != PIXFORMAT_JPEG || frame.len == 0) return;
  if (frame.len > PHOTO_JPEG_LIMIT) {
    photo.error = PhotoError::TooLarge;
    return;
  }
  photo.jpeg = static_cast<uint8_t *>(heap_caps_malloc(frame.len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!photo.jpeg) {
    photo.error = PhotoError::Memory;
    return;
  }
  memcpy(photo.jpeg, frame.buf, frame.len);
  photo.jpegSize = frame.len;
}

void collectTestBoxes(const ei_impulse_result_t &inference, DetectionResult &test) {
  test.inferenceMs = inference.timing.classification;
  for (size_t i = 0; i < inference.bounding_boxes_count; ++i) {
    const auto &box = inference.bounding_boxes[i];
    if (!box.label || !validProductLabel(box.label) ||
        !(box.value >= EI_CLASSIFIER_OBJECT_DETECTION_THRESHOLD && box.value <= 1) ||
        box.x >= MODEL_SIDE || box.y >= MODEL_SIDE || !box.width || !box.height) continue;
    if (test.boxCount == DETECTION_BOX_LIMIT) {
      test.truncated = true;
      break;
    }
    auto &detection = test.boxes[test.boxCount++];
    strcpy(detection.label, box.label);
    detection.confidence = box.value;
    detection.x = box.x;
    detection.y = box.y;
    const size_t availableWidth = MODEL_SIDE - box.x;
    const size_t availableHeight = MODEL_SIDE - box.y;
    detection.width = box.width > availableWidth ? availableWidth : box.width;
    detection.height = box.height > availableHeight ? availableHeight : box.height;
  }
}

Observation captureObservation(RowPhoto &photo, DetectionResult *test = nullptr) {
  camera_fb_t *frame = freshFrame();
  photo.capturedAt = rowPhotoTime();
  if (!frame) {
    photo.error = PhotoError::Capture;
    return {};
  }

  copyPhoto(*frame, photo);
  const bool decoded = decodeFrame(*frame);
  esp_camera_fb_return(frame);
  if (!decoded) {
    free(photo.jpeg);
    photo.jpeg = nullptr;
    photo.jpegSize = 0;
    photo.error = PhotoError::Decode;
    return {};
  }

  if (MODEL_SIDE != FRAME_SIDE &&
      ei::image::processing::resize_image(pixels, FRAME_SIDE, FRAME_SIDE,
                                         pixels, MODEL_SIDE, MODEL_SIDE, 3) != 0) {
    photo.error = PhotoError::Decode;
    return {};
  }

  ei::signal_t signal = {};
  signal.total_length = MODEL_PIXELS;
  signal.get_data = getImageData;
  ei_impulse_result_t result = {};
  const EI_IMPULSE_ERROR error = run_classifier(&signal, &result, false);
  if (error != EI_IMPULSE_OK) {
    Serial.printf("FOMO inference failed: %d\n", static_cast<int>(error));
    photo.error = PhotoError::Inference;
    return {};
  }
  if (test) {
    collectTestBoxes(result, *test);
    return {};
  }

  Observation observation;
  observation.available = true;
  for (size_t i = 0; i < result.bounding_boxes_count; ++i) {
    const auto &box = result.bounding_boxes[i];
    if (!box.label || !(box.value >= EI_CLASSIFIER_OBJECT_DETECTION_THRESHOLD)) continue;
    if (observation.count == OBSERVATION_LIMIT || !validProductLabel(box.label)) return {};
    strcpy(observation.labels[observation.count++], box.label);
  }
  return observation;
}

void cameraTask(void *) {
  CaptureRequest request;
  while (xQueueReceive(requests, &request, portMAX_DELAY) == pdTRUE) {
    if (request.detection.id[0]) {
      const uint32_t now = rowPhotoTime();
      if (now && now < request.detection.deadline) {
        DetectionResult test;
        test.request = request.detection;
        test.imageSide = FRAME_SIDE;
        test.modelSide = MODEL_SIDE;
        captureObservation(test.photo, &test);
        offerDetectionResult(test);
      }
      testCapturePending.store(false);
      continue;
    }
    CaptureResult result{request.stockToken, {}, {}};
    result.observation = captureObservation(result.photo);
    xQueueSend(results, &result, portMAX_DELAY);
  }
  vTaskDelete(nullptr);
}

void finishRowCapture(RowController &row, CaptureResult &result, uint32_t now) {
  const RowState before = row.state();
  const auto outcome = row.finishCapture(result.token, result.observation, now);
  auto &photo = result.photo;
  if (photo.capturedAt) {
    const auto &after = row.state();
    photo.reasons = photoSelector.select(outcome, before, after, photo.error, photoClockMs());
    if (photo.reasons) {
      photo.revision = after.revision;
      photo.alert = after.alert;
      offerRowPhoto(photo);
      return;
    }
  }
  free(photo.jpeg);
}
}

bool startRowVision() {
  if (!initCamera()) return false;
  if (requests) return true;  // Reuse the waiting worker after standby.
  pixels = static_cast<uint8_t *>(
      heap_caps_aligned_alloc(16, FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  requests = xQueueCreate(1, sizeof(CaptureRequest));
  results = xQueueCreate(1, sizeof(CaptureResult));
  if (pixels && requests && results &&
      xTaskCreate(cameraTask, "shelf-camera", 12288, nullptr, 1, nullptr) == pdPASS) {
    Serial.printf("SmartShelf FOMO camera ready (%u x %u)\n",
                  static_cast<unsigned>(MODEL_SIDE), static_cast<unsigned>(MODEL_SIDE));
    return true;
  }
  Serial.println("Could not start the camera worker");
  if (requests) vQueueDelete(requests);
  if (results) vQueueDelete(results);
  free(pixels);
  requests = results = nullptr;
  pixels = nullptr;
  standbyRowVision();
  return false;
}

bool rowVisionBusy() {
  return capturePending || testCapturePending.load();
}

void resumeRowVisionStandby() {
  // The sensor remained powered in software standby. Do not start XCLK
  // just to put it back to sleep when a disturbance has already gone away.
  stopCameraClock();
  cameraState = CameraState::Standby;
}

bool rowVisionActive() { return cameraState == CameraState::Active; }

const char *rowVisionStatus() {
  if (cameraState == CameraState::Standby) return "standby";
  if (cameraState == CameraState::Active) return "enabled";
  return "unverified";
}

bool standbyRowVision() {
  // The worker returns both frames before posting the result. Only pollRowVision
  // clears capturePending after receiving it, even for a cancelled observation.
  if (rowVisionBusy()) return false;
  if (cameraState == CameraState::Standby) return true;
  if (!initCamera()) return false;

  // XIAO Sense has no PWDN pin. Write and check standby while SCCB and XCLK
  // are still available, then stop the driver and clock even on failure.
  const bool standby = setSensorStandby(esp_camera_sensor_get());
  const bool stopped = esp_camera_deinit() == ESP_OK;
  stopCameraClock();
  cameraState = standby && stopped ? CameraState::Standby : CameraState::Uninitialized;
  if (!standby || !stopped) Serial.println("Camera standby could not be verified");
  return cameraState == CameraState::Standby;
}

bool queueTestCapture(const DetectionRequest &detection) {
  if (!detection.id[0] || cameraState != CameraState::Active || !requests ||
      testCapturePending.exchange(true)) return false;
  const CaptureRequest request{0, detection};
  if (xQueueSend(requests, &request, 0) == pdTRUE) return true;
  testCapturePending.store(false);
  return false;
}

void pollRowVision(RowController &row, uint32_t now) {
  CaptureResult completed;
  if (capturePending && xQueueReceive(results, &completed, 0) == pdTRUE) {
    capturePending = false;
    finishRowCapture(row, completed, now);
  }
  if (capturePending) return;

  // A ULP wake is a candidate, not permission to start the camera. Recheck
  // the scale after camera startup before allocating a capture token.
  if (row.strategy().sleeps && cameraState != CameraState::Active && row.captureDue(now)) {
    startRowVision();
    if (cameraState == CameraState::Active) return;
    // On failure, use the normal unavailable-observation and retry path.
  }
  const uint32_t token = row.requestCapture(now);
  if (!token) return;
  const CaptureRequest request{token, {}};
  if (cameraState == CameraState::Active && requests &&
      xQueueSend(requests, &request, 0) == pdTRUE) {
    capturePending = true;
  } else {
    CaptureResult unavailable{token, {}, {}};
    unavailable.photo.capturedAt = rowPhotoTime();
    unavailable.photo.error = PhotoError::Capture;
    finishRowCapture(row, unavailable, now);
  }
}
