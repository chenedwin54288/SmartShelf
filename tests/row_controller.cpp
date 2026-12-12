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
  capture(row, seen({"Orange"}), 34300);
  assert(row.state().alert == Alert::Misplaced && row.state().count == 1);

  feed(row, 0, 34400, 35400);
  capture(row, seen({"Apple"}), 35400);
  assert(row.state().alert == Alert::Misplaced);
  feed(row, 0, 35500, 36300);
  assert(row.requestCapture(36300) == 0);
  row.sampleWeight(0, 36400);
  capture(row, {}, 36400);
  assert(row.state().alert == Alert::ReviewRequired && row.state().count == 1);
  feed(row, 0, 36500, 66400);
  capture(row, seen({}), 66400);
  assert(row.assigned() && row.state().count == 0 && row.state().alert == Alert::None);

  feed(row, 200, 66500, 67500);
  const auto moving = row.requestCapture(67500);
  assert(moving);
  row.sampleWeight(210, 67600);
  assert(row.finishCapture(moving, seen({"Apple"}), 67600) == CaptureOutcome::Discarded);
  assert(row.state().count == 0);

  feed(row, 200, 67700, 68700);
  const auto resetting = row.requestCapture(68700);
  assert(resetting);
  const auto oldRevision = row.state().revision;
  row.reset();
  assert(row.finishCapture(resetting, seen({"Apple"}), 68700) == CaptureOutcome::Discarded);
  assert(!row.assigned() && row.state().count == 0 && row.state().revision == oldRevision + 1);

  RowController reboot;
  reboot.restore(row.state());
  assert(reboot.state().revision == row.state().revision);
  assert(!reboot.assigned());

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
