#include "RowApp.h"

#include <Arduino.h>
#include <HX711.h>
#include <Preferences.h>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "RowController.h"
#include "RowSync.h"
#include "RowVision.h"

namespace {
RowController row;

// XIAO ESP32-S3 Sense header pins. These are separate from the camera bus.
constexpr uint8_t HX711_DATA = 1;    // D0
constexpr uint8_t HX711_CLOCK = 2;   // D1
constexpr uint8_t REGISTER_PIN = 4;  // D3
constexpr uint8_t RESET_PIN = 5;     // D4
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

void handleCalibrationCommand(const char *command) {
  if (row.assigned()) {
    Serial.println("Reset the row before calibrating");
    return;
  }
  if (calibrationStep != CalibrationStep::Idle) {
    Serial.println("Calibration is collecting samples");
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
  Serial.println("Commands: t (empty platform), c <known grams>");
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
        command[length] = '\0';
        if (!handleExtraCommand || !handleExtraCommand(command)) {
          handleCalibrationCommand(command);
        }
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
  return validProductLabel(state.product) && std::isfinite(state.unitGrams) && state.unitGrams > 0;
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
    case Feedback::Cleared: Serial.println("Row reset"); break;
    case Feedback::None: break;
  }
}
}  // namespace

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
  const bool cameraReady = startRowVision();
  if (!startRowSync(RowMode::Running, cameraReady)) Serial.println("AWS sync disabled or unavailable");
  if (savedRevision) offerSnapshot(row.state());
  scale.begin(HX711_DATA, HX711_CLOCK);
  registerButton.begin();
  resetButton.begin();
  calibrationStoreReady = calibrationStore.begin("shelf-scale");
  if (calibrationStoreReady && calibrationStore.getBytesLength("calibration") == sizeof(calibration)) {
    calibrationStore.getBytes("calibration", &calibration, sizeof(calibration));
  }
}

void pollRow(RowCommandHandler handleExtraCommand) {
  const uint32_t now = millis();
  const bool reset = resetButton.pressed(now);
  const bool registerItem = registerButton.pressed(now);
  const uint32_t previousRevision = row.state().revision;
  if (reset) row.reset();
  else if (registerItem && calibrationStep == CalibrationStep::Idle) row.registerItem(now);
  pollScale(now);
  pollSerial(handleExtraCommand);
  if (calibrationStep == CalibrationStep::Idle) {
    pollRowVision(row, millis());
  }
  printFeedback(row.takeFeedback());
  const RowState &state = row.state();
  if (state.revision != previousRevision) {
    Serial.printf("Product %s | Count %u | Alert %s\n",
                  row.assigned() ? state.product : "unassigned",
                  static_cast<unsigned>(state.count), alertName(state.alert));
  }
  persistInventory(now);
  delay(1);
}
