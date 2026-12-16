// Run the real boot menu against a fake clock, USB serial stream and wake cause.
#include "Arduino.h"
#include "esp_sleep.h"
#include "../SmartShelfRow/RowMode.h"
#include "../SmartShelfRow/RowSync.h"
#include <cassert>

TestSerial Serial;
static uint32_t now;
static bool networkStarted;
static bool connected;
static WakeCause cause;

uint32_t millis() { return now; }
void delay(uint32_t ms) { now += ms; }
WakeCause esp_sleep_get_wakeup_cause() { return cause; }
void startRowNetwork() { networkStarted = true; }
bool rowWifiConnected() { return connected; }

static StartupMode boot(std::string input, bool wifi, WakeCause wake = ESP_SLEEP_WAKEUP_UNDEFINED,
                        bool allowNetwork = true) {
  now = 0;
  cause = wake;
  networkStarted = false;
  connected = wifi;
  Serial = {input, "", 0};
  return selectStartupMode(allowNetwork);
}

int main() {
  assert(boot("status\r\ntest-mode\r\n", true) == StartupMode::Test);
  assert(networkStarted && now == 0);
  assert(boot("bad input\nrun-mode\n", false) == StartupMode::Running);
  assert(networkStarted && now == 10000);
  assert(boot("status\n", true) == StartupMode::Running && now == 30000);
  assert(boot("test-mode invalid-long-command\n", false) == StartupMode::Running && now == 40000);
  assert(boot("status\n", false, ESP_SLEEP_WAKEUP_UNDEFINED, false) == StartupMode::Running);
  assert(!networkStarted && now == 30000);
  assert(boot("run-mode\n", false, ESP_SLEEP_WAKEUP_UNDEFINED, false) == StartupMode::Running);
  assert(!networkStarted && now == 0);
  for (auto wake : {ESP_SLEEP_WAKEUP_ULP, ESP_SLEEP_WAKEUP_EXT1}) {
    assert(boot("test-mode\n", false, wake) == StartupMode::Running);
    assert(!networkStarted && now == 0 && Serial.pos == 0 && Serial.output.empty());
  }
}
