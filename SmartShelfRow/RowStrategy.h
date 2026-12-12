#pragma once

#include "RowTypes.h"

enum class RowMode : uint8_t { Vision = 'A', Fusion = 'B', LowPower = 'C', Weight = 'D' };
constexpr float CHANGE_GRAMS = 5.0f;
constexpr float STABILITY_GRAMS = 2.0f;
constexpr uint32_t SETTLE_MS = 1000;

struct Decision {
  uint8_t count;
  Alert alert;
};

// Stateless experiment policies. The controller owns timing, registration,
// capture tokens and durable state. Hardware follows the selected policy.
class RowStrategy {
 public:
  const RowMode mode;
  const char *const name;
  const bool usesScale;
  const bool usesCamera;
  const bool sleeps;

  virtual bool checkDue(float deltaGrams, uint32_t elapsedMs) const = 0;
  virtual Decision evaluate(const RowState &state, float grams, const Observation &seen) const = 0;

 protected:
  RowStrategy(RowMode mode, const char *name, bool scale, bool camera, bool sleep = false)
      : mode(mode), name(name), usesScale(scale), usesCamera(camera), sleeps(sleep) {}
  ~RowStrategy() = default;
};

const RowStrategy &strategyFor(RowMode mode);
bool parseMode(char letter, RowMode &mode);
