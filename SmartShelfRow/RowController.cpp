#include "RowController.h"

#include <cmath>
#include <cstring>

namespace {
constexpr uint32_t WEIGHT_FRESH_MS = 500;
constexpr uint32_t RETRY_MS = 1000;
constexpr uint32_t REGISTER_TIMEOUT_MS = 15000;
constexpr float EMPTY_GRAMS = 5.0f;
constexpr float MIN_UNIT_GRAMS = 20.0f;
constexpr float UNIT_TOLERANCE = 0.15f;
}

bool validProductLabel(const char *label) {
  for (uint8_t i = 0; i < PRODUCT_LABEL_SIZE; ++i) {
    const char ch = label[i];
    if (ch == '\0') return i != 0;
    const bool letter = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
    const bool digit = ch >= '0' && ch <= '9';
    if (!letter && !digit && ch != ' ' && ch != '_' && ch != '-' && ch != '.') return false;
  }
  return false;
}

const char *alertName(Alert alert) {
  switch (alert) {
    case Alert::Misplaced: return "misplaced";
    case Alert::ReviewRequired: return "review_required";
    case Alert::None: return "none";
  }
  return "review_required";
}

void RowController::restore(const RowState &state) {
  *this = RowController();
  state_ = state;
}

void RowController::resumeFromSleep(float grams) {
  if (assigned() && std::isfinite(grams)) {
    checkedWeight_ = grams;
    hasCheckedWeight_ = true;
  }
}

bool RowController::weightFresh(uint32_t now) const {
  return hasWeight_ && now - lastSample_ <= WEIGHT_FRESH_MS;
}

bool RowController::weightSettled(uint32_t now) const {
  return weightFresh(now) && now - stableSince_ >= ROW_SETTLE_MS;
}

bool RowController::needsVerification() const {
  return assigned() && (!hasCheckedWeight_ || fabsf(grams_ - checkedWeight_) >= ROW_CHANGE_GRAMS);
}

bool RowController::readyForSleep(uint32_t now) const {
  return assigned() && idle() && weightSettled(now) && !needsVerification();
}

void RowController::sampleWeight(float grams, uint32_t now) {
  if (!std::isfinite(grams)) return;
  if (!weightFresh(now) || fabsf(grams - stabilityAnchor_) > ROW_STABILITY_GRAMS) {
    stabilityAnchor_ = grams;
    stableSince_ = now;
    activeToken_ = 0;
    if (operation_ == Operation::Verify) operation_ = Operation::Idle;
  }
  hasWeight_ = true;
  grams_ = grams;
  lastSample_ = now;
}

void RowController::begin(Operation operation, uint32_t now) {
  operation_ = operation;
  operationStarted_ = now;
  retried_ = false;
}

void RowController::registerItem(uint32_t now) {
  if (assigned()) {
    feedback_ = Feedback::ResetFirst;
  } else if (!weightFresh(now)) {
    feedback_ = Feedback::ScaleUnavailable;
  } else if (operation_ == Operation::Idle) {
    begin(Operation::Register, now);
  }
}

void RowController::reset() {
  const uint32_t revision = state_.revision + 1;
  state_ = RowState();
  state_.revision = revision;
  operation_ = Operation::Idle;
  activeToken_ = 0;
  hasCheckedWeight_ = false;
  feedback_ = Feedback::Cleared;
}

void RowController::expireRegistration(uint32_t now) {
  if (operation_ == Operation::Register && now - operationStarted_ >= REGISTER_TIMEOUT_MS) {
    operation_ = Operation::Idle;
    activeToken_ = 0;
    feedback_ = Feedback::RegistrationFailed;
  }
}

bool RowController::captureDue(uint32_t now) const {
  if (activeToken_ || !weightSettled(now)) return false;
  if (idle()) return needsVerification();
  if (operation_ == Operation::Register) return now - operationStarted_ < REGISTER_TIMEOUT_MS;
  return !retried_ || now - retryStarted_ >= RETRY_MS;
}

uint32_t RowController::requestCapture(uint32_t now) {
  expireRegistration(now);
  if (!captureDue(now)) return 0;
  if (idle()) begin(Operation::Verify, now);
  if (++nextToken_ == 0) ++nextToken_;
  activeToken_ = nextToken_;
  captureWeight_ = grams_;
  return activeToken_;
}

bool RowController::validObservation(const Observation &observation) const {
  if (!observation.available || observation.count > OBSERVATION_LIMIT) return false;
  for (uint8_t i = 0; i < observation.count; ++i) {
    if (!validProductLabel(observation.labels[i])) return false;
  }
  return true;
}

CaptureOutcome RowController::finishCapture(uint32_t token, const Observation &observation,
                                            uint32_t now) {
  expireRegistration(now);
  if (!token || token != activeToken_) return CaptureOutcome::Discarded;
  activeToken_ = 0;
  if (!weightFresh(now) || fabsf(grams_ - captureWeight_) > ROW_STABILITY_GRAMS) {
    if (operation_ == Operation::Verify) operation_ = Operation::Idle;
    return CaptureOutcome::Discarded;
  }
  if (operation_ == Operation::Register) {
    finishRegistration(observation);
    return CaptureOutcome::Registration;
  }
  if (operation_ == Operation::Verify) {
    verify(observation, now);
    return operation_ == Operation::Idle ? CaptureOutcome::Verification : CaptureOutcome::RetryPending;
  }
  return CaptureOutcome::Discarded;
}

void RowController::finishRegistration(const Observation &observation) {
  operation_ = Operation::Idle;
  if (!validObservation(observation) || observation.count != 1 || captureWeight_ < MIN_UNIT_GRAMS) {
    feedback_ = Feedback::RegistrationFailed;
    return;
  }
  strcpy(state_.product, observation.labels[0]);
  state_.unitGrams = captureWeight_;
  state_.count = 1;
  ++state_.revision;
  feedback_ = Feedback::Registered;
  hasCheckedWeight_ = true;
  checkedWeight_ = captureWeight_;
}

void RowController::verify(const Observation &observation, uint32_t now) {
  if (validObservation(observation)) {
    for (uint8_t i = 0; i < observation.count; ++i) {
      if (strcmp(state_.product, observation.labels[i]) != 0) {
        completeCheck(state_.count, Alert::Misplaced);
        return;
      }
    }
    const float expected = state_.unitGrams * observation.count;
    const float tolerance = fmaxf(EMPTY_GRAMS, expected * UNIT_TOLERANCE);
    if (observation.count <= ROW_CAPACITY && fabsf(captureWeight_ - expected) <= tolerance) {
      completeCheck(observation.count, Alert::None);
      return;
    }
  }
  if (!retried_) {
    retryStarted_ = now;
    retried_ = true;
    return;
  }
  completeCheck(state_.count, Alert::ReviewRequired);
}

void RowController::completeCheck(uint8_t count, Alert alert) {
  if (count != state_.count || alert != state_.alert) {
    state_.count = count;
    state_.alert = alert;
    ++state_.revision;
  }
  checkedWeight_ = captureWeight_;
  hasCheckedWeight_ = true;
  operation_ = Operation::Idle;
}

Feedback RowController::takeFeedback() {
  const Feedback feedback = feedback_;
  feedback_ = Feedback::None;
  return feedback;
}
