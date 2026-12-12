#include "../SmartShelfRow/RowController.h"
#include "../SmartShelfRow/RowPhoto.h"

#include <cassert>
#include <cstring>
#include <initializer_list>

namespace {
Observation frame(const char *label) {
  Observation seen;
  seen.available = true;
  if (label) {
    seen.count = 1;
    std::strcpy(seen.labels[0], label);
  }
  return seen;
}

void registration() {
  RowController row;
  row.selectMode(RowMode::Vision);
  row.registerItem(0);  // No scale samples in A.
  assert(!row.requestCapture(400));
  const auto token = row.requestCapture(500);
  assert(token);
  const RowState before = row.state();
  const auto outcome = row.finishCapture(token, frame("cake"), 500);
  assert(outcome == CaptureOutcome::Registration);
  RowPhotoSelector photos;
  assert(photos.select(outcome, before, row.state(), PhotoError::None, 500) == PhotoLowStock);
  assert(row.takeFeedback() == Feedback::Registered);
  assert(row.cameraChecks() == 0);
  assert(!std::strcmp(row.state().product, "cake"));
  assert(row.state().count == 1 && row.state().unitGrams == 0);

  row.selectMode(RowMode::Weight);
  assert(!row.start(600));  // A camera label alone cannot calibrate D.
  assert(row.takeFeedback() == Feedback::MissingUnitWeight);
  row.reset();
  for (uint32_t t = 1000; t <= 2000; t += 100) row.sampleWeight(200, t);
  row.registerItem(2000, "cake");
  assert(row.takeFeedback() == Feedback::Registered);
  assert(row.cameraChecks() == 0);
  assert(!std::strcmp(row.state().product, "cake"));
  assert(row.state().count == 1 && row.state().unitGrams == 200);
  assert(!row.requestCapture(2000));
}

void switchDuringCapture() {
  RowController row;
  row.restore({"cake", 200, 1});
  row.selectMode(RowMode::Vision);
  assert(row.start(0));
  const auto pending = row.requestCapture(1000);
  assert(pending);

  row.selectMode(RowMode::Weight);
  const RowState before = row.state();
  const auto outcome = row.finishCapture(pending, frame(nullptr), 1100);
  assert(outcome == CaptureOutcome::Discarded);
  RowPhotoSelector photos;
  assert(!photos.select(outcome, before, row.state(), PhotoError::Capture, 1100));
  assert(row.state().count == 1);  // Ignore A's late frame.
  for (uint32_t t = 1100; t <= 2100; t += 100) row.sampleWeight(0, t);
  assert(row.state().count == 1);  // D is still paused.
  assert(row.start(2100));
  row.sampleWeight(0, 2200);
  assert(row.state().count == 0);
}

void photoAfterRetry(RowMode mode) {
  RowController row;
  row.restore({"cake", 200, 2});
  row.selectMode(mode);
  assert(row.start(0));
  RowPhotoSelector photos;
  for (uint32_t t = 0; t <= 1000; t += 100) row.sampleWeight(200, t);
  const auto token = row.requestCapture(1000);
  assert(token);
  const RowState full = row.state();
  const auto first = row.finishCapture(token, {}, 1000);
  assert(first == CaptureOutcome::RetryPending);
  assert(!photos.select(first, full, row.state(), PhotoError::Capture, 1000));
  assert(!row.readyForSleep(1000));

  // A successful retry yields one photo with both reasons, no transient error.
  for (uint32_t t = 1100; t <= 2000; t += 100) row.sampleWeight(200, t);
  const auto retry = row.requestCapture(2000);
  assert(retry && retry != token);
  const auto final = row.finishCapture(retry, frame("cake"), 2000);
  assert(final == CaptureOutcome::Verification);
  assert(photos.select(final, full, row.state(), PhotoError::None, 2000) ==
         (PhotoPeriodic | PhotoLowStock));
  assert(row.readyForSleep(2000) == (mode == RowMode::LowPower));
}

void confirmWakeBeforeCamera() {
  RowController row;
  row.restore({"fisherman", 20.92f, 0, Alert::Misplaced});
  row.selectMode(RowMode::LowPower);
  row.resumeFromSleep(28, 2);  // Preserve actual mass even if the count is zero.
  assert(row.start(0));
  for (uint32_t t = 0; t <= 2000; t += 100) {
    row.sampleWeight(t == 300 ? 126.45f : 28, t);
    assert(!row.captureDue(t));
    assert(!row.requestCapture(t));
  }
  assert(row.readyForSleep(2000));
  assert(row.checkedWeight() == 28 && row.cameraChecks() == 2);

  // Wake on removal. Starting the driver must not issue a stale frame
  // if the packet comes back before the camera is ready.
  for (uint32_t t = 2100; t <= 3100; t += 100) {
    row.sampleWeight(0, t);
    assert(row.captureDue(t) == (t == 3100));
  }
  assert(!row.readyForSleep(3100) && row.cameraChecks() == 2);
  row.sampleWeight(28, 3500);
  assert(!row.requestCapture(3500));
  for (uint32_t t = 3600; t <= 4600; t += 100) row.sampleWeight(0, t);
  assert(row.captureDue(4600));
  const auto token = row.requestCapture(4600);
  assert(token && row.cameraChecks() == 3 && !row.captureDue(4600));
  assert(row.finishCapture(token, frame(nullptr), 4600) == CaptureOutcome::Verification);
  assert(row.readyForSleep(4600) && row.state().alert == Alert::None);
}

void experiment(RowMode mode) {
  RowController row;
  row.restore({"cake", 200, 0});
  row.selectMode(mode);
  assert(!row.running());
  assert(row.strategy().usesCamera == (mode != RowMode::Weight));
  assert(row.strategy().usesScale == (mode != RowMode::Vision));
  assert(row.strategy().sleeps == (mode == RowMode::LowPower));
  assert(row.start(0));

  // Each scene starts at the specified second. Both products weigh 200 g.
  struct Scene { uint32_t second; const char *item; };
  constexpr Scene scenes[] = {
    {0, nullptr}, {31, "cake"}, {46, nullptr},
    {61, "nakd"}, {76, nullptr}, {91, "cake"}
  };
  constexpr size_t sceneCount = sizeof(scenes) / sizeof(scenes[0]);
  unsigned captures = 0;
  RowPhotoSelector photos;
  unsigned periodicPhotos = 0;
  unsigned misplacedPhotos = 0;
  for (size_t i = 0; i < sceneCount; ++i) {
    const auto &scene = scenes[i];
    const uint32_t from = scene.second * 1000;
    // Keep the last scene unchanged for longer than the old 30 s timer.
    const uint32_t through = i + 1 < sceneCount ? scenes[i + 1].second * 1000 - 100 : 130000;
    if (mode == RowMode::LowPower && i > 0) {
      // Model a ULP wake with a fresh controller and a restarted millis().
      // After "nakd", the observed baseline is 200 g despite a count of zero.
      const RowState saved = row.state();
      const float baseline = row.checkedWeight();
      const uint32_t checks = row.cameraChecks();
      row.restore(saved);
      row.selectMode(mode);
      row.resumeFromSleep(baseline, checks);
      assert(row.start(0));
    }

    const float grams = scene.item ? 200 : 0;
    for (uint32_t t = from; t <= through; t += 100) {
      const uint32_t now = mode == RowMode::LowPower ? t - from : t;
      if (mode != RowMode::Vision) row.sampleWeight(grams, now);
      const auto token = row.requestCapture(now);
      if (token) {
        ++captures;
        if (mode != RowMode::Vision) assert(i > 0 && t == from + 1000);
        const RowState before = row.state();
        const auto outcome = row.finishCapture(token, frame(scene.item), now);
        assert(outcome == CaptureOutcome::Verification);
        const auto reasons = photos.select(outcome, before, row.state(), PhotoError::None, t);
        if (reasons & PhotoPeriodic) ++periodicPhotos;
        if (reasons & PhotoMisplaced) ++misplacedPhotos;
      }
      if (t == from + 1000 || t == through) {
        // Weight alone cannot distinguish the equal-mass wrong product.
        const bool misplaced = mode != RowMode::Weight && scene.item &&
                               !std::strcmp(scene.item, "nakd");
        assert(row.state().alert == (misplaced ? Alert::Misplaced : Alert::None));
        assert(row.state().count == (scene.item && !misplaced ? 1 : 0));
        if (mode != RowMode::Vision) assert(row.checkedWeight() == grams);
        assert(row.readyForSleep(now) == (mode == RowMode::LowPower));
      }
    }
    assert(row.cameraChecks() == captures);
    if (mode == RowMode::Vision) assert(captures == through / 1000);
    else if (mode == RowMode::Weight) assert(captures == 0);
    else assert(captures == i);  // Exactly one per change, including after wake.
  }
  assert(misplacedPhotos == (mode == RowMode::Weight ? 0u : 1u));
  // Thirty-second photo eligibility never schedules another inference.
  if (mode == RowMode::Vision) assert(periodicPhotos == 5);  // 1, 31, 61, 91, 121 s.
  // C retains selection history across wakes even though each wake restarts millis().
  if (mode == RowMode::Fusion || mode == RowMode::LowPower) assert(periodicPhotos == 3);  // 32, 62, 92 s.
  if (mode == RowMode::Weight) assert(periodicPhotos == 0);
}
}

int main() {
  registration();
  switchDuringCapture();
  confirmWakeBeforeCamera();
  RowMode parsed;
  assert(!parseMode('X', parsed));
  for (auto mode : {RowMode::Vision, RowMode::Fusion, RowMode::LowPower, RowMode::Weight}) {
    assert(parseMode(static_cast<char>(mode), parsed) && parsed == mode);
    assert(parseMode(static_cast<char>(mode) + ('a' - 'A'), parsed) && parsed == mode);
    if (mode != RowMode::Weight) photoAfterRetry(mode);
    experiment(mode);
  }
}
