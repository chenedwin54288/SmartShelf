#include "RowController.h"

#include <cmath>
#include <cstring>

namespace {
constexpr uint32_t HANDS_OFF_MS = 500;
constexpr uint32_t WEIGHT_FRESH_MS = 500;
constexpr uint32_t RETRY_MS = 1000;
constexpr uint32_t REGISTER_TIMEOUT_MS = 15000;
constexpr float MIN_UNIT_GRAMS = 20.0f;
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
  checkedWeight_ = state.count * state.unitGrams;
}

void RowController::resumeFromSleep(float grams, uint32_t checks) {
  cameraChecks_ = checks;
  // A wrong item can be on the shelf while the confirmed count is still zero.
  if (assigned() && std::isfinite(grams)) checkedWeight_ = grams;
}

void RowController::selectMode(RowMode mode) {
  stop();
  if (!strategy().usesScale) checkedWeight_ = state_.count * state_.unitGrams;
  strategy_ = &strategyFor(mode);
  cameraChecks_ = 0;
  hasWeight_ = false;
}

bool RowController::start(uint32_t now) {
  if (strategy().usesScale && assigned() && state_.unitGrams < MIN_UNIT_GRAMS) {
    feedback_ = Feedback::MissingUnitWeight;
    return false;
  }
  if (!running_) lastCheck_ = now;
  running_ = true;
  return true;
}

void RowController::stop() {
  running_ = false;
  cancelOperation();
}

bool RowController::weightFresh(uint32_t now) const {
  return hasWeight_ && now - lastSample_ <= WEIGHT_FRESH_MS;
}

bool RowController::settled(uint32_t now) const {
  return weightFresh(now) && now - stableSince_ >= SETTLE_MS;
}

bool RowController::checkDue(uint32_t now) const {
  return running_ && assigned() && strategy().checkDue(grams_ - checkedWeight_, now - lastCheck_);
}

bool RowController::readyForSleep(uint32_t now) const {
  return strategy().sleeps && running_ && assigned() && operation_ == Operation::Idle &&
         settled(now) && !checkDue(now);
}

void RowController::sampleWeight(float grams, uint32_t now) {
  if (!strategy().usesScale || !std::isfinite(grams)) return;
  if (!weightFresh(now) || fabsf(grams - stabilityAnchor_) > STABILITY_GRAMS) {
    stabilityAnchor_ = grams;
    stableSince_ = now;
    activeToken_ = 0;
    if (operation_ == Operation::Verify) cancelOperation();
  }
  hasWeight_ = true;
  grams_ = grams;
  lastSample_ = now;
  if (!strategy().usesCamera) processWeightOnly(now);
}

void RowController::begin(Operation operation, uint32_t now) {
  operation_ = operation;
  operationStarted_ = now;
  retried_ = false;
}

void RowController::cancelOperation() {
  operation_ = Operation::Idle;
  activeToken_ = 0;
  retried_ = false;
}

void RowController::registerItem(uint32_t now, const char *label) {
  if (assigned()) {
    feedback_ = Feedback::ResetFirst;
  } else if (strategy().usesScale && !weightFresh(now)) {
    feedback_ = Feedback::ScaleUnavailable;
  } else if (operation_ == Operation::Idle) {
    if (!strategy().usesCamera) {
      // A button alone cannot identify a product. Use a neutral name unless
      // the operator supplies the SKU through the serial register command.
      if (!label) label = "weight-only";
      if (!validProductLabel(label)) {
        feedback_ = Feedback::InvalidLabel;
        return;
      }
      strcpy(manualLabel_, label);
    }
    begin(Operation::Register, now);
    if (!strategy().usesCamera) processWeightOnly(now);
  }
}

void RowController::reset() {
  const uint32_t revision = state_.revision + 1;
  state_ = RowState();
  state_.revision = revision;
  cancelOperation();
  checkedWeight_ = 0;
  feedback_ = Feedback::Cleared;
}

void RowController::expireRegistration(uint32_t now) {
  if (operation_ == Operation::Register && now - operationStarted_ >= REGISTER_TIMEOUT_MS) {
    cancelOperation();
    feedback_ = Feedback::RegistrationFailed;
  }
}

void RowController::processWeightOnly(uint32_t now) {
  expireRegistration(now);
  if (!settled(now)) return;
  captureWeight_ = grams_;
  if (operation_ == Operation::Register) {
    finishRegistration(manualLabel_, now);
  } else if (checkDue(now)) {
    completeCheck(now, strategy().evaluate(state_, grams_, {}));
  }
}

bool RowController::captureDue(uint32_t now) const {
  if (!strategy().usesCamera || activeToken_) return false;
  if (strategy().usesScale && !settled(now)) return false;
  if (operation_ == Operation::Idle) return checkDue(now);
  if (operation_ == Operation::Register) {
    const uint32_t age = now - operationStarted_;
    return age < REGISTER_TIMEOUT_MS && (strategy().usesScale || age >= HANDS_OFF_MS);
  }
  return !retried_ || now - retryStarted_ >= RETRY_MS;
}

uint32_t RowController::requestCapture(uint32_t now) {
  expireRegistration(now);
  if (!captureDue(now)) return 0;
  if (operation_ == Operation::Idle) begin(Operation::Verify, now);
  if (operation_ == Operation::Verify) ++cameraChecks_;
  if (++nextToken_ == 0) ++nextToken_;
  activeToken_ = nextToken_;
  captureWeight_ = strategy().usesScale ? grams_ : 0;
  return activeToken_;
}

CaptureOutcome RowController::finishCapture(uint32_t token, const Observation &observation,
                                            uint32_t now) {
  expireRegistration(now);
  if (!token || token != activeToken_) return CaptureOutcome::Discarded;
  activeToken_ = 0;
  if (strategy().usesScale && (!weightFresh(now) || fabsf(grams_ - captureWeight_) > STABILITY_GRAMS)) {
    if (operation_ == Operation::Verify) cancelOperation();
    return CaptureOutcome::Discarded;
  }
  if (operation_ == Operation::Register) {
    const bool single = observation.available && observation.count == 1;
    finishRegistration(single ? observation.labels[0] : nullptr, now);
    return CaptureOutcome::Registration;
  }
  const Decision decision = strategy().evaluate(state_, captureWeight_, observation);
  if (decision.alert == Alert::ReviewRequired && !retried_) {
    retryStarted_ = now;
    retried_ = true;
    return CaptureOutcome::RetryPending;
  }
  completeCheck(now, decision);
  return CaptureOutcome::Verification;
}

void RowController::finishRegistration(const char *label, uint32_t now) {
  cancelOperation();
  if (!label || !validProductLabel(label) || (strategy().usesScale && captureWeight_ < MIN_UNIT_GRAMS)) {
    feedback_ = Feedback::RegistrationFailed;
    return;
  }
  strcpy(state_.product, label);
  state_.unitGrams = captureWeight_;
  state_.count = 1;
  ++state_.revision;
  feedback_ = Feedback::Registered;
  checkedWeight_ = captureWeight_;
  lastCheck_ = now;
}

void RowController::completeCheck(uint32_t now, Decision decision) {
  if (decision.count != state_.count || decision.alert != state_.alert) {
    state_.count = decision.count;
    state_.alert = decision.alert;
    ++state_.revision;
  }
  checkedWeight_ = captureWeight_;
  lastCheck_ = now;
  cancelOperation();
}

Feedback RowController::takeFeedback() {
  const Feedback feedback = feedback_;
  feedback_ = Feedback::None;
  return feedback;
}
