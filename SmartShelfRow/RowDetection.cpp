#include "RowDetection.h"

#include <cJSON.h>
#include <cstring>
#include <memory>

namespace {
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

bool readId(const cJSON *json, const char *key, char (&id)[DETECTION_ID_SIZE]) {
  const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, key));
  if (!value || strlen(value) != sizeof(id) - 1 || strspn(value, "0123456789abcdef") != sizeof(id) - 1) {
    return false;
  }
  strcpy(id, value);
  return true;
}

bool readPositiveInteger(const cJSON *json, const char *key, uint32_t &value) {
  const auto *field = cJSON_GetObjectItemCaseSensitive(json, key);
  if (!cJSON_IsNumber(field) || !(field->valuedouble >= 1 && field->valuedouble <= UINT32_MAX)) return false;
  value = static_cast<uint32_t>(field->valuedouble);
  return value == field->valuedouble;
}

bool appendBox(cJSON *boxes, const DetectionBox &box) {
  Json json(cJSON_CreateObject(), cJSON_Delete);
  if (!json || !cJSON_AddStringToObject(json.get(), "label", box.label) ||
      !cJSON_AddNumberToObject(json.get(), "confidence", box.confidence) ||
      !cJSON_AddNumberToObject(json.get(), "x", box.x) ||
      !cJSON_AddNumberToObject(json.get(), "y", box.y) ||
      !cJSON_AddNumberToObject(json.get(), "width", box.width) ||
      !cJSON_AddNumberToObject(json.get(), "height", box.height) ||
      !cJSON_AddItemToArray(boxes, json.get())) return false;
  json.release();
  return true;
}
}

bool parseDetectionRequest(const uint8_t *payload, size_t length, DetectionRequest &request) {
  if (!length || length > DETECTION_COMMAND_LIMIT || memchr(payload, '\0', length)) return false;
  char text[DETECTION_COMMAND_LIMIT + 1];
  memcpy(text, payload, length);
  text[length] = '\0';
  Json json(cJSON_ParseWithLengthOpts(text, length + 1, nullptr, true), cJSON_Delete);
  uint32_t version = 0;
  return cJSON_IsObject(json.get()) &&
         readPositiveInteger(json.get(), "schema_version", version) && version == 1 &&
         readId(json.get(), "request_id", request.id) && readId(json.get(), "boot_id", request.bootId) &&
         readPositiveInteger(json.get(), "sequence", request.sequence) &&
         readPositiveInteger(json.get(), "deadline", request.deadline);
}

size_t formatDetectionResult(const DetectionResult &result, char *output, size_t size) {
  Json json(cJSON_CreateObject(), cJSON_Delete);
  if (!json || !cJSON_AddNumberToObject(json.get(), "schema_version", 1) ||
      !cJSON_AddStringToObject(json.get(), "request_id", result.request.id) ||
      !cJSON_AddStringToObject(json.get(), "boot_id", result.request.bootId) ||
      !cJSON_AddNumberToObject(json.get(), "captured_at", result.photo.capturedAt) ||
      !cJSON_AddNumberToObject(json.get(), "jpeg_bytes", result.photo.jpegSize) ||
      !cJSON_AddNumberToObject(json.get(), "image_width", result.imageSide) ||
      !cJSON_AddNumberToObject(json.get(), "image_height", result.imageSide) ||
      !cJSON_AddNumberToObject(json.get(), "model_width", result.modelSide) ||
      !cJSON_AddNumberToObject(json.get(), "model_height", result.modelSide) ||
      !cJSON_AddNumberToObject(json.get(), "inference_ms", result.inferenceMs) ||
      !cJSON_AddBoolToObject(json.get(), "detections_truncated", result.truncated)) return 0;
  if (result.photo.error != PhotoError::None &&
      !cJSON_AddStringToObject(json.get(), "error", photoErrorName(result.photo.error))) return 0;

  cJSON *boxes = cJSON_AddArrayToObject(json.get(), "detections");
  if (!boxes) return 0;
  for (size_t i = 0; i < result.boxCount; ++i) {
    if (!appendBox(boxes, result.boxes[i])) return 0;
  }
  if (!cJSON_PrintPreallocated(json.get(), output, size, false)) return 0;
  const size_t length = strlen(output);
  if (length > PHOTO_METADATA_LIMIT) return 0;
  output[length] = '\n';
  return length + 1;
}
