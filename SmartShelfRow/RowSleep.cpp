#include "RowSleep.h"
#include "RowUlp.h"

#include <Arduino.h>
#include <cmath>
#include "driver/rtc_io.h"
#include "esp_sleep.h"

namespace {
constexpr gpio_num_t REGISTER_GPIO = static_cast<gpio_num_t>(REGISTER_PIN);
constexpr gpio_num_t RESET_GPIO = static_cast<gpio_num_t>(RESET_PIN);
constexpr uint64_t REGISTER_MASK = 1ULL << REGISTER_PIN;
constexpr uint64_t RESET_MASK = 1ULL << RESET_PIN;
constexpr uint64_t BUTTON_MASK = REGISTER_MASK | RESET_MASK;

// Retain the measured mass even if an alert prevented a change to confirmed stock.
RTC_DATA_ATTR float baseline = 0;
RTC_DATA_ATTR uint32_t revision = 0;

bool isShelfWake(esp_sleep_wakeup_cause_t cause) {
  return cause == ESP_SLEEP_WAKEUP_ULP || cause == ESP_SLEEP_WAKEUP_EXT1;
}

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

bool isRowSleepWake() {
  return isShelfWake(esp_sleep_get_wakeup_cause());
}

RowWake takeRowWake(RowController &row) {
  const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  const uint64_t buttons = cause == ESP_SLEEP_WAKEUP_EXT1 ? esp_sleep_get_ext1_wakeup_status() : 0;
  releasePins();
  if (!isShelfWake(cause)) return RowWake::Cold;

  const bool hasBaseline = row.assigned() && revision == row.state().revision && std::isfinite(baseline);
  if (hasBaseline) row.resumeFromSleep(baseline);
  if (cause == ESP_SLEEP_WAKEUP_EXT1) {
    Serial.printf("Button wake | GPIO mask 0x%llx\n", static_cast<unsigned long long>(buttons));
    if (buttons & ~BUTTON_MASK) return RowWake::Unknown;
    if (buttons & RESET_MASK) return RowWake::Reset;
    if (buttons & REGISTER_MASK) return RowWake::Register;
    return RowWake::Unknown;
  }
  if (rowUlpSensorFault()) return RowWake::SensorFault;
  if (!hasBaseline) return RowWake::Unknown;
  Serial.printf("ULP weight wake | baseline %.2f g | trigger raw %ld\n",
                baseline, static_cast<long>(rowUlpTriggerRaw()));
  return RowWake::Weight;
}

bool sleepUntilChange(const RowController &row, int32_t offset, float countsPerGram) {
  const float weight = row.checkedWeight();
  const double raw = offset + double(weight) * countsPerGram;
  const double scale = std::fabs(double(countsPerGram));
  const double threshold = std::ceil(scale * ROW_CHANGE_GRAMS);
  if (!std::isfinite(raw) || raw <= -8388608.5 || raw >= 8388607.5 ||
      !(threshold >= 1 && threshold <= 16777215)) return false;

  baseline = weight;
  revision = row.state().revision;
  if (enableButton(REGISTER_GPIO) && enableButton(RESET_GPIO) &&
      esp_sleep_enable_ext1_wakeup_io(BUTTON_MASK, ESP_EXT1_WAKEUP_ANY_LOW) == ESP_OK &&
      armRowUlp(static_cast<int32_t>(std::lround(raw)), static_cast<uint32_t>(threshold),
                static_cast<uint32_t>(std::floor(scale * ROW_STABILITY_GRAMS)))) {
    esp_deep_sleep_start();
  }
  esp_sleep_disable_ext1_wakeup_io(BUTTON_MASK);
  releasePins();
  return false;
}
