#include <Arduino.h>
#include <HX711.h>
#include <Preferences.h>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "RowController.h"
#include "RowSleep.h"
#include "RowSync.h"
#include "RowUlp.h"
#include "RowVision.h"

RowController row;
#if SMARTSHELF_BENCH
Observation benchObservation;
#endif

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

void printStatus() {
  const RowStrategy &policy = row.strategy();
  const char *monitoring = !row.running() ? "paused" :
      policy.usesScale && !calibrated() ? "waiting for calibration" : "running";
#if SMARTSHELF_BENCH
  const char *camera = policy.usesCamera ? "simulated" : "standby";
#else
  const char *camera = standbyPending ? "stopping" : rowVisionStatus();
#endif
  Serial.printf("Mode %c | %s | %s | HX711 %s | Camera %s\n",
                static_cast<char>(policy.mode), policy.name, monitoring,
                !policy.usesScale ? "power-down" : calibrated() ? "calibrated" : "uncalibrated",
                camera);
  Serial.printf("Automatic camera requests %lu\n", static_cast<unsigned long>(row.cameraChecks()));
  printInventory();
  if (row.assigned()) Serial.printf("Unit weight %.2f g\n", row.state().unitGrams);
  if (policy.sleeps) {
#if defined(SMARTSHELF_SIMULATION)
    Serial.println("Wokwi runs C awake to simulate weight events. No ULP or power measurement.");
#else
    if (wake == RowWake::Weight && calibrated()) {
      const int32_t raw = rowUlpTriggerRaw();
      Serial.printf("ULP weight wake | baseline %.2f g | trigger %.2f g | raw %ld\n",
                    wakeBaseline, (raw - calibration.offset) / calibration.countsPerGram,
                    static_cast<long>(raw));
    } else if (wake == RowWake::SensorFault) {
      Serial.println("ULP sensor fault wake");
    }
    Serial.println("C sleeps when assigned and stable. Press Register to wake and pause.");
#endif
  }
}

void printHelp() {
  Serial.println("mode a (vision) | mode b (fusion) | mode c (low-power fusion) | mode d (weight)");
  Serial.println("start | stop | status | register | register <label> (D) | reset | t | c <grams>");
#if SMARTSHELF_BENCH
  Serial.println("vision empty | vision unavailable | vision label|label");
#endif
}

void applyHardware() {
  if (row.strategy().usesScale) scale.power_up();
  else scale.power_down();
  standbyPending = !row.strategy().usesCamera || row.strategy().sleeps;
#if !SMARTSHELF_BENCH
  if (!standbyPending) startRowVision();
#endif
}

void selectMode(RowMode mode) {
  if (!inventoryStoreReady || inventoryStore.putUChar(MODE_KEY, static_cast<uint8_t>(mode)) != 1) {
    Serial.println("Could not save mode. Selection unchanged.");
    return;
  }
  resumeRowSync();
  row.selectMode(mode);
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
    RowMode mode;
    if (strlen(command) == 6 && parseMode(command[5], mode)) selectMode(mode);
    else Serial.println("Use mode a, mode b, mode c or mode d");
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
#if SMARTSHELF_BENCH
  if (strncmp(command, "vision ", 7) == 0) {
    Observation next;
    const char *input = command + 7;
    if (strcmp(input, "unavailable") != 0) {
      next.available = true;
      // Pipe separators also allow product labels with spaces.
      if (strcmp(input, "empty") == 0) input += strlen(input);
      while (*input) {
        const size_t length = strcspn(input, "|");
        if (next.count == OBSERVATION_LIMIT || !length || length >= PRODUCT_LABEL_SIZE) {
          Serial.println("Use vision empty, vision unavailable, or vision label|label");
          return;
        }
        char *label = next.labels[next.count++];
        memcpy(label, input, length);
        if (!validProductLabel(label)) {
          Serial.println("Invalid product label");
          return;
        }
        input += length;
        if (*input == '|') {
          ++input;
          if (*input == '\0') {
            Serial.println("Provide a label after each separator");
            return;
          }
        }
      }
    }
    benchObservation = next;
    Serial.println("Bench observation updated");
    return;
  }
#endif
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

void pollSerial() {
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
        if (length) handleCommand(command);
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
#if !defined(SMARTSHELF_SIMULATION)
  // Pulse 25 must return DOUT high. Reject a short to ground as a sensor fault.
  if (digitalRead(HX711_DATA) == LOW) return;
#endif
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

void setup() {
  Serial.begin(115200);
#if defined(SMARTSHELF_SIMULATION)
  Serial.println("SmartShelf row starting (Wokwi)");
#else
  Serial.println("SmartShelf row starting");
#endif
  inventoryStoreReady = inventoryStore.begin("shelf-stock");
  if (!inventoryStoreReady) Serial.println("Inventory storage unavailable");
  RowState stored;
  if (inventoryStoreReady && inventoryStore.getBytesLength(INVENTORY_KEY) == sizeof(stored) &&
      inventoryStore.getBytes(INVENTORY_KEY, &stored, sizeof(stored)) == sizeof(stored) &&
      validSavedState(stored)) {
    row.restore(stored);
    savedRevision = stored.revision;
  }
  RowMode mode = RowMode::Fusion;
  if (inventoryStoreReady) parseMode(inventoryStore.getUChar(MODE_KEY, 'B'), mode);
  row.selectMode(mode);
  wake = takeRowWake(row);
  wakeBaseline = row.checkedWeight();
#if !SMARTSHELF_BENCH
  if (wake != RowWake::Cold && row.strategy().sleeps) resumeRowVisionStandby();
#endif
  if (wake == RowWake::Reset) row.reset();
  if (wake == RowWake::SensorFault) Serial.println("ULP lost HX711 samples. Check wiring and send start.");
  // A cold boot in C stays reachable over USB. A scale wake resumes the
  // experiment, while Register is the way back to the serial controls.
  if (!row.strategy().sleeps || wake == RowWake::Weight) row.start(millis());
  if (!startRowSync()) Serial.println("AWS sync disabled or unavailable");
  if (savedRevision && wake != RowWake::Reset) offerSnapshot(row.state());
  scale.begin(HX711_DATA, HX711_CLOCK);
  registerButton.begin();
  resetButton.begin();
  calibrationStoreReady = calibrationStore.begin("shelf-scale");
  if (calibrationStoreReady && calibrationStore.getBytesLength("calibration") == sizeof(calibration)) {
    calibrationStore.getBytes("calibration", &calibration, sizeof(calibration));
  }
  applyHardware();
  printStatus();
  printHelp();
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
#if SMARTSHELF_BENCH
  if (const uint32_t token = row.requestCapture(now)) {
    row.finishCapture(token, benchObservation, now);
  }
#else
  // Drain cancelled frames too. Their old tokens cannot affect the new mode.
  pollRowVision(row, now);
#endif
  if (standbyPending && !rowVisionBusy()) {
    standbyPending = false;
    Serial.println(standbyRowVision() ? "Camera standby" : "Camera standby unverified");
  }
}

void pollSleep(uint32_t now) {
#if !defined(SMARTSHELF_SIMULATION)
  if (!row.strategy().sleeps) return;
  if (!row.readyForSleep(now) || rowVisionBusy() || row.state().revision != savedRevision ||
      calibrationStep != CalibrationStep::Idle || digitalRead(REGISTER_PIN) == LOW ||
      digitalRead(RESET_PIN) == LOW) {
    resumeRowSync();
    return;
  }
  if (!prepareRowSyncForSleep()) return;
  if (standbyRowVision()) {
    Serial.println("C entering deep sleep. Register wakes and pauses.");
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
#endif
}

void loop() {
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
  pollSerial();
  if (calibrationStep == CalibrationStep::Idle) pollCamera(millis());
  printFeedback(row.takeFeedback());
  if (row.state().revision != previousRevision) printInventory();
  persistInventory(millis());
  pollSleep(millis());
  delay(1);
}
