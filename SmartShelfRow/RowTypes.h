#pragma once

#include <stdint.h>

constexpr uint8_t ROW_CAPACITY = 2;
constexpr uint8_t PRODUCT_LABEL_SIZE = 32;
constexpr uint8_t OBSERVATION_LIMIT = 3;

/*
None: No alert

Misplaced: The camera detected a different product from the one registered for that row.
           For example, the row is assigned to cake and the camera sees nakd.

ReviewRequired: The system requires manual review of the detected product.
*/
enum class Alert : uint8_t { None, Misplaced, ReviewRequired };
enum class CaptureOutcome : uint8_t { Discarded, RetryPending, Registration, Verification };
enum class Feedback : uint8_t {
  None, Registered, RegistrationFailed, ResetFirst, ScaleUnavailable, Cleared, InvalidLabel, MissingUnitWeight
};

struct RowState {
  char product[PRODUCT_LABEL_SIZE] = {};
  float unitGrams = 0;
  uint8_t count = 0;
  Alert alert = Alert::None;
  uint32_t revision = 0;
};

struct Observation {
  bool available = false;
  uint8_t count = 0;
  char labels[OBSERVATION_LIMIT][PRODUCT_LABEL_SIZE] = {};
};

bool validProductLabel(const char *label);
const char *alertName(Alert alert);
