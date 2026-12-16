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

  // An unchanged row stays idle through repeated former verification intervals.
  feed(row, 200, 4400, 100000);
  assert(!row.captureDue(100000));
  assert(row.requestCapture(100000) == 0 && row.readyForSleep(100000));
  assert(!row.readyForSleep(100501));

  feed(row, 250, 100100, 101100);
  capture(row, seen({"Orange"}), 101100);
  assert(row.state().alert == Alert::Misplaced && row.state().count == 1);
  assert(row.checkedWeight() == 250 && row.readyForSleep(101100));

  // Restore the measured baseline, even when it differs from the confirmed stock's mass.
  RowController wake;
  wake.restore(row.state());
  wake.resumeFromSleep(row.checkedWeight());
  feed(wake, 260, 0, 400);
  feed(wake, 250, 500, 1500);
  assert(!wake.captureDue(1500) && wake.readyForSleep(1500));
  feed(wake, 254, 1600, 2600);
  assert(!wake.captureDue(2600) && wake.readyForSleep(2600));
  feed(wake, 255, 2700, 3700);
  assert(wake.captureDue(3700) && !wake.readyForSleep(3700));
  const auto awakeCapture = wake.requestCapture(3700);
  assert(awakeCapture && !wake.readyForSleep(3700));
  assert(wake.finishCapture(awakeCapture, seen({"Orange"}), 3700) == CaptureOutcome::Verification);
  assert(wake.checkedWeight() == 255 && wake.readyForSleep(3700));

  feed(row, 0, 101200, 102200);
  capture(row, seen({"Apple"}), 102200);
  assert(row.state().alert == Alert::Misplaced);
  feed(row, 0, 102300, 103100);
  assert(row.requestCapture(103100) == 0 && !row.readyForSleep(103100));
  row.sampleWeight(0, 103200);
  capture(row, {}, 103200);
  assert(row.state().alert == Alert::ReviewRequired && row.state().count == 1);
  feed(row, 0, 103300, 134000);
  assert(row.requestCapture(134000) == 0 && row.readyForSleep(134000));
  feed(row, 200, 134100, 135100);
  capture(row, seen({"Apple"}), 135100);
  feed(row, 0, 135200, 136200);
  capture(row, seen({}), 136200);
  assert(row.assigned() && row.state().count == 0 && row.state().alert == Alert::None);

  feed(row, 200, 136300, 137300);
  const auto moving = row.requestCapture(137300);
  assert(moving);
  row.sampleWeight(210, 137400);
  assert(row.finishCapture(moving, seen({"Apple"}), 137400) == CaptureOutcome::Discarded);
  assert(row.state().count == 0);

  feed(row, 200, 137500, 138500);
  const auto resetting = row.requestCapture(138500);
  assert(resetting);
  const auto oldRevision = row.state().revision;
  row.reset();
  assert(row.finishCapture(resetting, seen({"Apple"}), 138500) == CaptureOutcome::Discarded);
  assert(!row.assigned() && row.state().count == 0 && row.state().revision == oldRevision + 1);
  assert(!row.readyForSleep(138500));

  RowController reboot;
  reboot.restore(row.state());
  assert(reboot.state().revision == row.state().revision);
  assert(!reboot.assigned());

  RowController cold;
  cold.restore(wake.state());
  feed(cold, 255, 0, 1000);
  assert(cold.captureDue(1000) && !cold.readyForSleep(1000));
  capture(cold, seen({"Orange"}), 1000);
  assert(!cold.captureDue(1000) && cold.readyForSleep(1000));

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
