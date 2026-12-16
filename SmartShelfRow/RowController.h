#pragma once

#include <stdint.h>

constexpr uint8_t ROW_CAPACITY = 2;
constexpr uint8_t PRODUCT_LABEL_SIZE = 32;
constexpr uint8_t OBSERVATION_LIMIT = 3;
constexpr uint32_t ROW_SETTLE_MS = 1000;
constexpr float ROW_STABILITY_GRAMS = 2.0f;
constexpr float ROW_CHANGE_GRAMS = 5.0f;

/*
None: No alert

Misplaced: The camera detected a different product from the one registered for that row.
           For example, the row is assigned to cake and the camera sees nakd.

ReviewRequired: The system requires manual review of the detected product.
*/
enum class Alert : uint8_t { None, Misplaced, ReviewRequired };
enum class CaptureOutcome : uint8_t { Discarded, RetryPending, Registration, Verification };
enum class Feedback : uint8_t {
  None, Registered, RegistrationFailed, ResetFirst, ScaleUnavailable, Cleared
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

class RowController {
 public:
  void restore(const RowState &state);
  void resumeFromSleep(float grams);
  const RowState &state() const { return state_; }
  bool assigned() const { return state_.product[0] != '\0'; }
  bool idle() const { return operation_ == Operation::Idle; }
  float checkedWeight() const { return checkedWeight_; }
  bool readyForSleep(uint32_t now) const;

  void sampleWeight(float grams, uint32_t now);
  void registerItem(uint32_t now);
  void reset();

  // Check before starting the camera, then read the scale again before requesting a token.
  bool captureDue(uint32_t now) const;
  // Returns zero until a stable capture can start. Submit the observation
  // with this token after polling any pending button and weight input.
  uint32_t requestCapture(uint32_t now);
  CaptureOutcome finishCapture(uint32_t token, const Observation &observation, uint32_t now);
  Feedback takeFeedback();

 private:
  enum class Operation : uint8_t { Idle, Register, Verify };
  void begin(Operation operation, uint32_t now);
  void expireRegistration(uint32_t now);
  bool weightFresh(uint32_t now) const;
  bool weightSettled(uint32_t now) const;
  bool needsVerification() const;
  bool validObservation(const Observation &observation) const;
  void verify(const Observation &observation, uint32_t now);
  void completeCheck(uint8_t count, Alert alert);
  void finishRegistration(const Observation &observation);

  RowState state_;
  Operation operation_ = Operation::Idle;
  Feedback feedback_ = Feedback::None;
  bool hasWeight_ = false;
  bool hasCheckedWeight_ = false;
  bool retried_ = false;
  float grams_ = 0;
  float stabilityAnchor_ = 0;
  float checkedWeight_ = 0;
  float captureWeight_ = 0;
  uint32_t stableSince_ = 0;
  uint32_t lastSample_ = 0;
  uint32_t operationStarted_ = 0;
  uint32_t retryStarted_ = 0;
  uint32_t nextToken_ = 0;
  uint32_t activeToken_ = 0;
};
