#include "RowSleep.h"
#include "RowUlp.h"

#include <Arduino.h>
#include <cmath>
#include "driver/rtc_io.h"
#include "esp_sleep.h"

namespace {
constexpr gpio_num_t REGISTER_GPIO = static_cast<gpio_num_t>(REGISTER_PIN);
constexpr gpio_num_t RESET_GPIO = static_cast<gpio_num_t>(RESET_PIN);
constexpr uint64_t BUTTON_MASK = (1ULL << REGISTER_PIN) | (1ULL << RESET_PIN);

// Keep the *measured* baseline, including the mass of a misplaced item.
// Saving on each sleep in RTC memory avoids extra writes to flash.
RTC_DATA_ATTR float baseline = 0;
RTC_DATA_ATTR uint32_t revision = 0;
RTC_DATA_ATTR uint32_t cameraChecks = 0;

void releasePins() {
  stopRowUlp();
  rtc_gpio_deinit(REGISTER_GPIO);
  rtc_gpio_deinit(RESET_GPIO);
}

bool enableButton(gpio_num_t pin) {
  return rtc_gpio_init(pin) == ESP_OK &&
         rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY) == ESP_OK &&
         rtc_gpio_pulldown_dis(pin) == ESP_OK && rtc_gpio_pullup_en(pin) == ESP_OK;
}
}

RowWake takeRowWake(RowController &row) {
  const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  releasePins();
  if (cause != ESP_SLEEP_WAKEUP_ULP && cause != ESP_SLEEP_WAKEUP_EXT1) return RowWake::Cold;
  if (revision == row.state().revision) row.resumeFromSleep(baseline, cameraChecks);
  if (cause == ESP_SLEEP_WAKEUP_EXT1) {
    const uint64_t pins = esp_sleep_get_ext1_wakeup_status();
    return (pins & (1ULL << RESET_PIN)) ? RowWake::Reset : RowWake::Register;
  }
  return rowUlpSensorFault() ? RowWake::SensorFault : RowWake::Weight;
}

void sleepUntilChange(const RowController &row, int32_t offset, float countsPerGram) {
  baseline = row.checkedWeight();
  revision = row.state().revision;
  cameraChecks = row.cameraChecks();
  const double raw = offset + double(baseline) * countsPerGram;
  const double scale = fabs(double(countsPerGram));
  const double threshold = ceil(scale * CHANGE_GRAMS);
  if (!std::isfinite(raw) || raw < -8388608.5 || raw >= 8388607.5 ||
      !(threshold >= 1 && threshold <= 16777215)) return;
  if (enableButton(REGISTER_GPIO) && enableButton(RESET_GPIO) &&
      esp_sleep_enable_ext1_wakeup_io(BUTTON_MASK, ESP_EXT1_WAKEUP_ANY_LOW) == ESP_OK &&
      armRowUlp(static_cast<int32_t>(lround(raw)), static_cast<uint32_t>(threshold),
                static_cast<uint32_t>(floor(scale * STABILITY_GRAMS)))) {
    esp_deep_sleep_start();
  }
  esp_sleep_disable_ext1_wakeup_io(BUTTON_MASK);
  releasePins();
}

void printRowSleepStatus(RowWake wake, float baselineGrams, int32_t offset, float countsPerGram) {
  if (wake == RowWake::Weight && std::isfinite(countsPerGram) && fabsf(countsPerGram) >= 0.001f) {
    const int32_t raw = rowUlpTriggerRaw();
    Serial.printf("ULP weight wake | baseline %.2f g | trigger %.2f g | raw %ld\n",
                  baselineGrams, (raw - offset) / countsPerGram, static_cast<long>(raw));
  } else if (wake == RowWake::SensorFault) {
    Serial.println("ULP sensor fault wake");
  }
  Serial.println("C sleeps when assigned and stable. Reconnect USB power to change modes.");
}
