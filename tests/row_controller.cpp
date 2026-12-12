#include "../SmartShelfRow/RowController.h"

#include <cassert>
#include <cstring>
#include <initializer_list>

Observation seen(std::initializer_list<const char *> labels) {
  Observation result;
  result.available = true;
  for (const char *label : labels) std::strcpy(result.labels[result.count++], label);
  return result;
}

void feed(RowController &row, float grams, uint32_t from, uint32_t through) {
  for (uint32_t time = from; time <= through; time += 100) row.sampleWeight(grams, time);
}

void capture(RowController &row, const Observation &observation, uint32_t now) {
  const auto token = row.requestCapture(now);
  assert(token != 0);
  row.finishCapture(token, observation, now);
}

int main() {
  RowController row;
  row.registerItem(0);
  assert(row.takeFeedback() == Feedback::ScaleUnavailable);
  feed(row, 0, 0, 1000);
  row.registerItem(1000);
  capture(row, seen({}), 1000);
  assert(!row.assigned() && row.takeFeedback() == Feedback::RegistrationFailed);

  feed(row, 200, 1100, 2100);
  row.registerItem(2100);
  capture(row, seen({"Apple", "Apple"}), 2100);
  assert(!row.assigned());
  row.registerItem(2100);
  capture(row, {}, 2100);
  assert(!row.assigned());
  row.registerItem(2100);
  capture(row, seen({"Apple"}), 2100);
  assert(row.assigned() && row.state().count == 1 && row.state().revision == 1);
  row.registerItem(2100);
  assert(row.takeFeedback() == Feedback::ResetFirst);

  feed(row, 400, 2200, 3200);
  capture(row, seen({"Apple", "Apple"}), 3200);
  assert(row.state().count == 2);
  feed(row, 200, 3300, 4300);
  capture(row, seen({"Apple"}), 4300);
  assert(row.state().count == 1);

  feed(row, 200, 4400, 34200);
  assert(row.requestCapture(34200) == 0);
  row.sampleWeight(200, 34300);
  assert(row.requestCapture(34300) == 0);  // No 30-second fallback.
  feed(row, 260, 34400, 35400);
  capture(row, seen({"Orange"}), 35400);
  assert(row.state().alert == Alert::Misplaced && row.state().count == 1);

  feed(row, 0, 35500, 36500);
  capture(row, seen({"Apple"}), 36500);
  assert(row.state().alert == Alert::Misplaced);
  feed(row, 0, 36600, 37400);
  assert(row.requestCapture(37400) == 0);
  row.sampleWeight(0, 37500);
  capture(row, {}, 37500);
  assert(row.state().alert == Alert::ReviewRequired && row.state().count == 1);
  feed(row, 0, 37600, 67500);
  assert(row.requestCapture(67500) == 0);  // No periodic retry during an alert.
  feed(row, 200, 67600, 68600);
  capture(row, seen({"Apple"}), 68600);
  feed(row, 0, 68700, 69700);
  capture(row, seen({}), 69700);
  assert(row.assigned() && row.state().count == 0 && row.state().alert == Alert::None);

  feed(row, 200, 69800, 70800);
  const auto moving = row.requestCapture(70800);
  assert(moving);
  row.sampleWeight(210, 70900);
  assert(row.finishCapture(moving, seen({"Apple"}), 70900) == CaptureOutcome::Discarded);
  assert(row.state().count == 0);

  feed(row, 200, 71000, 72000);
  const auto resetting = row.requestCapture(72000);
  assert(resetting);
  const auto oldRevision = row.state().revision;
  row.reset();
  assert(row.finishCapture(resetting, seen({"Apple"}), 72000) == CaptureOutcome::Discarded);
  assert(!row.assigned() && row.state().count == 0 && row.state().revision == oldRevision + 1);

  RowController reboot;
  reboot.restore(row.state());
  assert(reboot.state().revision == row.state().revision);
  assert(!reboot.assigned());

  // A transient excursion that returns to baseline before settling is silent.
  RowController transient;
  transient.restore({"cake", 200, 0});
  feed(transient, 0, 0, 1000);
  feed(transient, 50, 1100, 1500);
  assert(!transient.requestCapture(1500));
  feed(transient, 0, 1600, 3000);
  assert(!transient.requestCapture(3000));

  for (RowMode mode : {RowMode::Fusion, RowMode::LowPower}) {
    RowController retry;
    retry.restore({"cake", 200, 0});
    retry.selectMode(mode);
    assert(retry.start(0));
    feed(retry, 4, 0, 1000);
    assert(!retry.requestCapture(1000));
    feed(retry, 200, 1100, 2100);
    capture(retry, {}, 2100);
    feed(retry, 200, 2200, 3000);
    assert(!retry.requestCapture(3000) && !retry.readyForSleep(3000));
    retry.sampleWeight(200, 3100);
    capture(retry, {}, 3100);
    assert(retry.state().alert == Alert::ReviewRequired);
    for (uint32_t t = 3200; t <= 70000; t += 100) {
      retry.sampleWeight(200, t);
      assert(!retry.requestCapture(t));
    }
    assert(retry.readyForSleep(70000) == (mode == RowMode::LowPower));
    assert(!retry.readyForSleep(71000));  // Sensor went stale.
  }

  RowController weight;
  weight.restore({"cake", 200, 1});
  weight.selectMode(RowMode::Weight);
  assert(weight.start(0));
  feed(weight, 270, 0, 1000);
  assert(weight.state().alert == Alert::ReviewRequired && weight.state().count == 1);
  feed(weight, 399, 1100, 2100);
  assert(weight.state().alert == Alert::None && weight.state().count == 2);
  feed(weight, 600, 2200, 3200);
  assert(weight.state().alert == Alert::ReviewRequired && weight.state().count == 2);

  RowController slowCamera;
  feed(slowCamera, 200, 0, 1000);
  slowCamera.registerItem(1000);
  const auto inProgress = slowCamera.requestCapture(1000);
  assert(inProgress);
  feed(slowCamera, 200, 1100, 16000);
  assert(slowCamera.finishCapture(inProgress, seen({"cake"}), 16000) == CaptureOutcome::Discarded);
  assert(!slowCamera.assigned());
  assert(slowCamera.takeFeedback() == Feedback::RegistrationFailed);

  slowCamera.registerItem(16000);
  auto token = slowCamera.requestCapture(16000);
  assert(slowCamera.finishCapture(token, seen({"cake"}), 16000) == CaptureOutcome::Registration);
  feed(slowCamera, 400, 16100, 17100);
  token = slowCamera.requestCapture(17100);
  assert(slowCamera.finishCapture(token, {}, 17100) == CaptureOutcome::RetryPending);
  feed(slowCamera, 400, 17200, 18100);
  token = slowCamera.requestCapture(18100);
  assert(slowCamera.finishCapture(token, {}, 18100) == CaptureOutcome::Verification);
  assert(slowCamera.state().alert == Alert::ReviewRequired && slowCamera.state().count == 1);
}
