#pragma once

#include "RowStrategy.h"

class RowController {
 public:
  void restore(const RowState &state);
  const RowState &state() const { return state_; }
  bool assigned() const { return state_.product[0] != '\0'; }

  const RowStrategy &strategy() const { return *strategy_; }
  void selectMode(RowMode mode);
  bool start(uint32_t now);
  void stop();
  bool running() const { return running_; }
  bool idle() const { return operation_ == Operation::Idle; }
  bool readyForSleep(uint32_t now) const;
  float checkedWeight() const { return checkedWeight_; }
  uint32_t cameraChecks() const { return cameraChecks_; }
  void resumeFromSleep(float grams, uint32_t checks);

  void sampleWeight(float grams, uint32_t now);
  void registerItem(uint32_t now, const char *label = nullptr);
  void reset();

  // Submit observations only with the returned nonzero token. Read buttons
  // and scale first so an old frame can never undo a reset or mode change.
  bool captureDue(uint32_t now) const;
  uint32_t requestCapture(uint32_t now);
  CaptureOutcome finishCapture(uint32_t token, const Observation &observation, uint32_t now);
  Feedback takeFeedback();

 private:
  enum class Operation : uint8_t { Idle, Register, Verify };
  void begin(Operation operation, uint32_t now);
  void cancelOperation();
  void expireRegistration(uint32_t now);
  bool weightFresh(uint32_t now) const;
  bool settled(uint32_t now) const;
  bool checkDue(uint32_t now) const;
  void processWeightOnly(uint32_t now);
  void completeCheck(uint32_t now, Decision decision);
  void finishRegistration(const char *label, uint32_t now);

  const RowStrategy *strategy_ = &strategyFor(RowMode::Fusion);
  bool running_ = true;
  RowState state_;
  Operation operation_ = Operation::Idle;
  Feedback feedback_ = Feedback::None;
  bool hasWeight_ = false;
  bool retried_ = false;
  char manualLabel_[PRODUCT_LABEL_SIZE] = {};
  float grams_ = 0;
  float stabilityAnchor_ = 0;
  float checkedWeight_ = 0;
  float captureWeight_ = 0;
  uint32_t stableSince_ = 0;
  uint32_t lastSample_ = 0;
  uint32_t lastCheck_ = 0;
  uint32_t operationStarted_ = 0;
  uint32_t retryStarted_ = 0;
  uint32_t cameraChecks_ = 0;
  uint32_t nextToken_ = 0;
  uint32_t activeToken_ = 0;
};
