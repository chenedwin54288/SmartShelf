#include "RowStrategy.h"

#include <cmath>
#include <cstring>

namespace {
constexpr uint32_t VISION_PERIOD_MS = 1000;
constexpr float EMPTY_GRAMS = 5.0f;
constexpr float UNIT_TOLERANCE = 0.15f;

bool matchesWeight(float grams, float expected) {
  return fabsf(grams - expected) <= fmaxf(EMPTY_GRAMS, expected * UNIT_TOLERANCE);
}

Decision identify(const RowState &state, const Observation &seen) {
  if (!seen.available || seen.count > OBSERVATION_LIMIT) return {state.count, Alert::ReviewRequired};
  for (uint8_t i = 0; i < seen.count; ++i) {
    if (!validProductLabel(seen.labels[i])) return {state.count, Alert::ReviewRequired};
    if (strcmp(state.product, seen.labels[i])) return {state.count, Alert::Misplaced};
  }
  if (seen.count > ROW_CAPACITY) return {state.count, Alert::ReviewRequired};
  return {seen.count, Alert::None};
}

class VisionOnly final : public RowStrategy {
 public:
  VisionOnly() : RowStrategy(RowMode::Vision, "Vision only", false, true) {}
  bool checkDue(float, uint32_t elapsedMs) const override {
    return elapsedMs >= VISION_PERIOD_MS;
  }
  Decision evaluate(const RowState &state, float, const Observation &seen) const override {
    return identify(state, seen);
  }
};

class WeightTriggered : public RowStrategy {
 public:
  bool checkDue(float deltaGrams, uint32_t) const final {
    return fabsf(deltaGrams) >= CHANGE_GRAMS;
  }
 protected:
  WeightTriggered(RowMode mode, const char *name, bool camera, bool sleep = false)
      : RowStrategy(mode, name, true, camera, sleep) {}
};

class Fusion : public WeightTriggered {
 public:
  Fusion() : WeightTriggered(RowMode::Fusion, "Sensor fusion", true) {}
  Decision evaluate(const RowState &state, float grams, const Observation &seen) const final {
    const Decision result = identify(state, seen);
    if (result.alert == Alert::None && !matchesWeight(grams, state.unitGrams * result.count)) {
      return {state.count, Alert::ReviewRequired};
    }
    return result;
  }
 protected:
  Fusion(RowMode mode, const char *name) : WeightTriggered(mode, name, true, true) {}
};

// C uses exactly the same event threshold and decision as B. The ULP watches
// the scale between events and the main CPU confirms the change after wake.
class LowPowerFusion final : public Fusion {
 public:
  LowPowerFusion() : Fusion(RowMode::LowPower, "Low-power fusion") {}
};

class WeightOnly final : public WeightTriggered {
 public:
  WeightOnly() : WeightTriggered(RowMode::Weight, "Weight only", false) {}
  Decision evaluate(const RowState &state, float grams, const Observation &) const override {
    const float units = roundf(grams / state.unitGrams);
    if (units >= 0 && units <= ROW_CAPACITY && matchesWeight(grams, units * state.unitGrams)) {
      return {static_cast<uint8_t>(units), Alert::None};
    }
    return {state.count, Alert::ReviewRequired};
  }
};
}

const RowStrategy &strategyFor(RowMode mode) {
  static const VisionOnly vision;
  static const Fusion fusion;
  static const LowPowerFusion lowPower;
  static const WeightOnly weight;
  switch (mode) {
    case RowMode::Vision: return vision;
    case RowMode::LowPower: return lowPower;
    case RowMode::Weight: return weight;
    case RowMode::Fusion: return fusion;
  }
  return fusion;
}

bool parseMode(char letter, RowMode &mode) {
  if (letter >= 'a' && letter <= 'd') letter -= 'a' - 'A';
  if (letter < 'A' || letter > 'D') return false;
  mode = static_cast<RowMode>(letter);
  return true;
}
