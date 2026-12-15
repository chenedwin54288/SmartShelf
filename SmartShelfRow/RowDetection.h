#pragma once

#include "RowPhoto.h"

constexpr size_t DETECTION_ID_SIZE = 33;
constexpr size_t DETECTION_COMMAND_LIMIT = 384;
constexpr uint8_t DETECTION_BOX_LIMIT = 16;

struct DetectionRequest {
  char id[DETECTION_ID_SIZE] = {};
  char bootId[DETECTION_ID_SIZE] = {};
  uint32_t sequence = 0;
  uint32_t deadline = 0;
};

struct DetectionBox {
  char label[PRODUCT_LABEL_SIZE] = {};
  float confidence = 0;
  uint16_t x = 0;
  uint16_t y = 0;
  uint16_t width = 0;
  uint16_t height = 0;
};

struct DetectionResult {
  DetectionRequest request;
  RowPhoto photo;
  uint16_t imageSide = 0;
  uint16_t modelSide = 0;
  uint32_t inferenceMs = 0;
  uint8_t boxCount = 0;
  bool truncated = false;
  DetectionBox boxes[DETECTION_BOX_LIMIT];
};

bool parseDetectionRequest(const uint8_t *payload, size_t length, DetectionRequest &request);
size_t formatDetectionResult(const DetectionResult &result, char *output, size_t size);
