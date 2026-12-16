#include "RowApp.h"

#include <Arduino.h>
#include <HX711.h>
#include <Preferences.h>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "RowController.h"
#include "RowSelection.h"
#include "RowSleep.h"
#include "RowSync.h"
#include "RowVision.h"

namespace {
RowController row;
RowSelection selection;

constexpr uint32_t DEBOUNCE_MS = 35;
constexpr uint8_t CALIBRATION_SAMPLES = 10;

class Button {
 public:
  explicit Button(uint8_t pin) : pin_(pin) {}

  void begin() {
    pinMode(pin_, INPUT_PULLUP);
    observed_ = stable_ = digitalRead(pin_) == LOW;
  }

  bool pressed(uint32_t now) {
    const bool down = digitalRead(pin_) == LOW;
    if (down != observed_) {
      observed_ = down;
      changedAt_ = now;
    }
    if (stable_ == observed_ || now - changedAt_ < DEBOUNCE_MS) return false;
    stable_ = observed_;
    return stable_;
  }

 private:
  const uint8_t pin_;
  bool observed_ = false;
  bool stable_ = false;
  uint32_t changedAt_ = 0;
};

struct Calibration {
  int32_t offset = 0;
  float countsPerGram = 0;
};

enum class CalibrationStep : uint8_t { Idle, Tare, Reference };

HX711 scale;
Preferences calibrationStore;
Preferences inventoryStore;
constexpr char INVENTORY_KEY[] = "row-v1";
constexpr char MODE_KEY[] = "mode";
bool standbyPending = false;
RowWake wake = RowWake::Cold;
float wakeBaseline = 0;
bool inventoryStoreReady = false;
uint32_t savedRevision = 0;
uint32_t lastSaveAttempt = 0;
bool saveFailed = false;
Button registerButton(REGISTER_PIN);
Button resetButton(RESET_PIN);
Calibration calibration;
CalibrationStep calibrationStep = CalibrationStep::Idle;
bool calibrationStoreReady = false;
bool tareRecorded = false;
int32_t pendingOffset = 0;
float referenceGrams = 0;
uint8_t sampleCount = 0;
int64_t sampleSum = 0;
uint32_t calibrationStarted = 0;
uint32_t lastWeightReport = 0;

bool calibrated() {
  return std::isfinite(calibration.countsPerGram) &&
         fabsf(calibration.countsPerGram) >= 0.001f;
}

void startCalibration(CalibrationStep step) {
  calibrationStep = step;
  calibrationStarted = millis();
  sampleCount = 0;
  sampleSum = 0;
}

void printInventory() {
  const RowState &state = row.state();
  Serial.printf("Product %s | Count %u | Alert %s\n",
                row.assigned() ? state.product : "unassigned",
                static_cast<unsigned>(state.count), alertName(state.alert));
}

void printLink(bool force) {
  if (selection.mode != RowMode::LowPower) return;
  static RowLink previous = {"", false, 0};
  const auto link = rowLink();
  if (!force && !strcmp(link.radio, previous.radio) && previous.mqtt == link.mqtt &&
      previous.ack == link.ack) return;
  Serial.printf("C WiFi %s | radio %s | MQTT %s | ack %lu\n",
                selection.wifiName(), link.radio, link.mqtt ? "online" : "offline",
                static_cast<unsigned long>(link.ack));
  previous = link;
}

void printStatus() {
  const RowStrategy &policy = row.strategy();
  const char *monitoring = !row.running() ? "paused" :
      policy.usesScale && !calibrated() ? "waiting for calibration" : "running";
  const char *camera = standbyPending ? "stopping" : rowVisionStatus();
  Serial.printf("Mode %c | %s | %s | HX711 %s | Camera %s\n",
                static_cast<char>(policy.mode), policy.name, monitoring,
                !policy.usesScale ? "power-down" : calibrated() ? "calibrated" : "uncalibrated",
                camera);
  Serial.printf("Automatic camera requests %lu\n", static_cast<unsigned long>(row.cameraChecks()));
  printLink(true);
  printInventory();
  if (row.assigned()) Serial.printf("Unit weight %.2f g\n", row.state().unitGrams);
  if (selection.deepSleep()) {
    printRowSleepStatus(wake, wakeBaseline, calibration.offset, calibration.countsPerGram);
  } else if (policy.sleeps) {
    Serial.println("C connected reference. CPU awake, ULP inactive, camera on demand.");
  }
}

void printHelp() {
  Serial.println("mode a (vision) | mode b (fusion) | mode c (low-power fusion) | mode d (weight)");
  Serial.println("mode c wake (default) | mode c off (ULP, no AWS) | mode c connected (awake)");
  Serial.println("start | stop | status | register | register <label> (D) | reset | t | c <grams>");
}

bool applyHardware() {
  if (row.strategy().usesScale) scale.power_up();
  else scale.power_down();
  standbyPending = !row.strategy().usesCamera || row.strategy().sleeps;
  return !standbyPending && startRowVision();
}

void selectMode(RowSelection next) {
  if (!inventoryStoreReady || inventoryStore.putUChar(MODE_KEY, next.savedCode()) != 1) {
    Serial.println("Could not save mode. Selection unchanged.");
    return;
  }
  selection = next;
  setRowOffline(selection.offline());
  resumeRowSync();
  row.selectMode(selection.mode);
  applyHardware();
  printStatus();
  Serial.println("Mode saved. Send start to monitor.");
}

void handleCommand(const char *command) {
  if (strcmp(command, "help") == 0) return printHelp();
  if (strcmp(command, "status") == 0 || strcmp(command, "mode") == 0) return printStatus();
  if (strcmp(command, "stop") == 0) {
    row.stop();
    resumeRowSync();
    return printStatus();
  }
  if (strcmp(command, "reset") == 0) {
    row.reset();
    return;
  }
  if (calibrationStep != CalibrationStep::Idle) {
    Serial.println("Calibration is collecting samples");
    return;
  }
  if (strncmp(command, "mode ", 5) == 0) {
    RowSelection next;
    if (RowSelection::parse(command + 5, next)) selectMode(next);
    else Serial.println("Use mode a, mode b, mode c [wake|off|connected] or mode d");
    return;
  }
  if (strcmp(command, "start") == 0) {
    if (row.strategy().usesScale && !calibrated()) {
      Serial.println("Calibrate first with t and c <grams>");
      return;
    }
    if (row.start(millis())) printStatus();
    return;
  }
  if (strcmp(command, "register") == 0) return row.registerItem(millis());
  if (strncmp(command, "register ", 9) == 0) {
    if (row.strategy().usesCamera) Serial.println("Use register without a label in camera modes");
    else row.registerItem(millis(), command + 9);
    return;
  }
  if (strcmp(command, "t") != 0 && strncmp(command, "c ", 2) != 0) return printHelp();
  if (!row.strategy().usesScale) {
    Serial.println("HX711 is off. Select mode b, c or d to calibrate.");
    return;
  }
  if (row.assigned()) {
    Serial.println("Reset the row before calibrating");
    return;
  }
  if (strcmp(command, "t") == 0) {
    tareRecorded = false;
    startCalibration(CalibrationStep::Tare);
    return;
  }
  if (strncmp(command, "c ", 2) == 0) {
    char *end = nullptr;
    const float grams = strtof(command + 2, &end);
    if (!tareRecorded || end == command + 2 || *end != '\0' ||
        !std::isfinite(grams) || grams <= 0) {
      Serial.println("Tare first, then enter c <known grams>");
      return;
    }
    referenceGrams = grams;
    startCalibration(CalibrationStep::Reference);
    return;
  }
}

void pollSerial(RowCommandHandler handleExtraCommand) {
  static char command[96];
  static size_t length = 0;
  static bool overflow = false;
  while (Serial.available()) {
    const char ch = Serial.read();
    if (ch == '\r' || ch == '\n') {
      if (overflow) Serial.println("Command too long");
      if (!overflow && length) {
        while (length && command[length - 1] == ' ') --length;
        command[length] = '\0';
        if (length && (!handleExtraCommand || !handleExtraCommand(command))) handleCommand(command);
      }
      length = 0;
      overflow = false;
    } else if (length < sizeof(command) - 1) {
      command[length++] = ch;
    } else {
      overflow = true;
    }
  }
}

void collectCalibrationSample(int32_t raw) {
  sampleSum += raw;
  if (++sampleCount < CALIBRATION_SAMPLES) return;
  const auto step = calibrationStep;
  calibrationStep = CalibrationStep::Idle;
  if (step == CalibrationStep::Tare) {
    pendingOffset = sampleSum / sampleCount;
    tareRecorded = true;
    Serial.println("Tare sampled. Place a known weight and enter c <known grams>");
    return;
  }
  const float mean = static_cast<float>(sampleSum) / sampleCount;
  Calibration next;
  next.offset = pendingOffset;
  next.countsPerGram = (mean - pendingOffset) / referenceGrams;
  if (!std::isfinite(next.countsPerGram) || fabsf(next.countsPerGram) < 0.001f) {
    Serial.println("Calibration failed: measured change too small");
    return;
  }
  if (!calibrationStoreReady ||
      calibrationStore.putBytes("calibration", &next, sizeof(next)) != sizeof(next)) {
    Serial.println("Calibration could not be saved");
    return;
  }
  calibration = next;
  Serial.println("Calibration saved. Remove the reference weight.");
}

void pollScale(uint32_t now) {
  if (calibrationStep != CalibrationStep::Idle && now - calibrationStarted >= 5000) {
    calibrationStep = CalibrationStep::Idle;
    Serial.println("Calibration timed out. Check HX711 wiring.");
  }
  if (!scale.is_ready()) return;
  const int32_t raw = scale.read();
  if (!scaleDataReleased()) return;
  // The HX711 clips at either rail. A saturated sample is never a stable event.
  if (raw == -8388608 || raw == 8388607) return;
  if (calibrationStep != CalibrationStep::Idle) {
    collectCalibrationSample(raw);
    return;
  }
  const float grams = calibrated() ? (raw - calibration.offset) / calibration.countsPerGram : 0;
  if (calibrated()) row.sampleWeight(grams, now);
  if (now - lastWeightReport < 1000) return;
  lastWeightReport = now;
  if (calibrated()) {
    Serial.printf("Weight %.2f g\n", grams);
  } else {
    Serial.println("Scale uncalibrated. Enter t with the platform empty.");
  }
}

bool validSavedState(const RowState &state) {
  if (state.revision == 0 || state.count > ROW_CAPACITY ||
      state.alert > Alert::ReviewRequired) return false;
  if (!state.product[0]) {
    return state.count == 0 && state.unitGrams == 0 && state.alert == Alert::None;
  }
  // A can register without a scale. Scale-based modes require a unit mass at start.
  return validProductLabel(state.product) && std::isfinite(state.unitGrams) && state.unitGrams >= 0;
}

void persistInventory(uint32_t now) {
  const RowState &state = row.state();
  if (state.revision == savedRevision || (saveFailed && now - lastSaveAttempt < 250)) return;
  lastSaveAttempt = now;
  if (!inventoryStoreReady ||
      inventoryStore.putBytes(INVENTORY_KEY, &state, sizeof(state)) != sizeof(state)) {
    saveFailed = true;
    Serial.println("Could not save row inventory");
    return;
  }
  savedRevision = state.revision;
  saveFailed = false;
  offerSnapshot(state);
}

void printFeedback(Feedback feedback) {
  switch (feedback) {
    case Feedback::Registered: Serial.println("Product registered"); break;
    case Feedback::RegistrationFailed: Serial.println("Place one supported item and try Register again"); break;
    case Feedback::ResetFirst: Serial.println("Reset the row before registering a new item"); break;
    case Feedback::ScaleUnavailable: Serial.println("Calibrate the scale and check that it is reporting weight"); break;
    case Feedback::InvalidLabel: Serial.println("Use a valid product label of 1 to 31 characters"); break;
    case Feedback::MissingUnitWeight: Serial.println("This assignment has no unit weight. Reset and register one item in B, C or D."); break;
    case Feedback::Cleared: Serial.println("Row reset"); break;
    case Feedback::None: break;
  }
}

void pollCamera(uint32_t now) {
  // Drain cancelled frames too. Their old tokens cannot affect the new mode.
  pollRowVision(row, now);
  // Keep camera timing the same in every C trial. Never keep the sensor
  // active just to wait for an AWS acknowledgement after a completed event.
  const bool idleCamera = selection.mode == RowMode::LowPower && row.idle() && rowVisionActive();
  if ((standbyPending || idleCamera) && !rowVisionBusy() && !row.captureDue(now)) {
    standbyPending = false;
    Serial.println(standbyRowVision() ? "Camera standby" : "Camera standby unverified");
  }
}

void pollSleep(uint32_t now) {
  if (!selection.deepSleep()) return;
  if (!row.readyForSleep(now) || rowVisionBusy() || row.state().revision != savedRevision ||
      calibrationStep != CalibrationStep::Idle || digitalRead(REGISTER_PIN) == LOW ||
      digitalRead(RESET_PIN) == LOW) {
    resumeRowSync();
    return;
  }
  if (!prepareRowSyncForSleep()) return;
  if (standbyRowVision()) {
    printLink(true);
    Serial.println("C entering deep sleep. Reconnect USB power to change modes.");
    Serial.flush();
    sleepUntilChange(row, calibration.offset, calibration.countsPerGram);
  }
  // A failed sleep setup must leave controls and the sensor accessible.
  row.stop();
  scale.begin(HX711_DATA, HX711_CLOCK);
  registerButton.begin();
  resetButton.begin();
  applyHardware();
  resumeRowSync();
  Serial.println("C paused. Camera standby or ULP setup failed. Check hardware before start.");
}

}  // namespace

bool savedRowOffline() {
  Preferences saved;
  if (!saved.begin("shelf-stock", true)) return false;
  const auto stored = RowSelection::restore(saved.getUChar(MODE_KEY, 'B'));
  saved.end();
  return stored.offline();
}

void startRow(const char *startupMessage) {
  Serial.println(startupMessage);
  inventoryStoreReady = inventoryStore.begin("shelf-stock");
  if (!inventoryStoreReady) Serial.println("Inventory storage unavailable");
  RowState stored;
  if (inventoryStoreReady && inventoryStore.getBytesLength(INVENTORY_KEY) == sizeof(stored) &&
      inventoryStore.getBytes(INVENTORY_KEY, &stored, sizeof(stored)) == sizeof(stored) &&
      validSavedState(stored)) {
    row.restore(stored);
    savedRevision = stored.revision;
  }
  if (inventoryStoreReady) selection = RowSelection::restore(inventoryStore.getUChar(MODE_KEY, 'B'));
  row.selectMode(selection.mode);
  setRowOffline(selection.offline());
  wake = takeRowWake(row);
  wakeBaseline = row.checkedWeight();
  if (wake != RowWake::Cold && row.strategy().sleeps) resumeRowVisionStandby();
  if (wake == RowWake::Reset) row.reset();
  if (wake == RowWake::SensorFault) Serial.println("ULP lost HX711 samples. Check wiring and send start.");
  // A cold boot in C stays reachable over USB. A scale wake resumes the
  // experiment, while Register is the way back to the serial controls.
  if (!row.strategy().sleeps || (selection.deepSleep() && wake == RowWake::Weight)) row.start(millis());
  scale.begin(HX711_DATA, HX711_CLOCK);
  registerButton.begin();
  resetButton.begin();
  calibrationStoreReady = calibrationStore.begin("shelf-scale");
  if (calibrationStoreReady && calibrationStore.getBytesLength("calibration") == sizeof(calibration)) {
    calibrationStore.getBytes("calibration", &calibration, sizeof(calibration));
  }
  const bool cameraReady = applyHardware();
  if (!startRowSync(StartupMode::Running, cameraReady)) Serial.println("AWS sync disabled or unavailable");
  if (savedRevision && wake != RowWake::Reset) offerSnapshot(row.state());
  printStatus();
  printHelp();
}

void pollRow(RowCommandHandler handleExtraCommand) {
  const uint32_t now = millis();
  const bool reset = resetButton.pressed(now);
  const bool registerItem = registerButton.pressed(now);
  const uint32_t previousRevision = row.state().revision;
  if (reset) row.reset();
  else if (registerItem && calibrationStep == CalibrationStep::Idle) {
    if (row.strategy().sleeps && row.assigned()) row.stop();
    else row.registerItem(now);
  }
  if (row.strategy().usesScale) pollScale(now);
  pollSerial(handleExtraCommand);
  if (calibrationStep == CalibrationStep::Idle) pollCamera(millis());
  printFeedback(row.takeFeedback());
  if (row.state().revision != previousRevision) printInventory();
  persistInventory(millis());
  static uint32_t lastLinkReport = 0;
  if (millis() - lastLinkReport >= 100) {
    lastLinkReport = millis();
    printLink(false);
  }
  pollSleep(millis());
  delay(1);
}
