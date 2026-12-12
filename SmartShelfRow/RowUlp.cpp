#include "RowUlp.h"

#if defined(ARDUINO_ARCH_ESP32) && !defined(SMARTSHELF_SIMULATION)
#include "sdkconfig.h"
#endif

#if CONFIG_IDF_TARGET_ESP32S3 && CONFIG_ULP_COPROC_ENABLED && CONFIG_ULP_COPROC_TYPE_FSM

#include "RowSleep.h"
#include "driver/rtc_io.h"
#include "esp_rom_sys.h"
#include "esp_sleep.h"
#include "esp32s3/ulp.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/rtc_io_channel.h"
#include "soc/rtc_io_reg.h"
#include "soc/sens_reg.h"

namespace {
constexpr gpio_num_t DATA = GPIO_NUM_1;
constexpr gpio_num_t CLOCK = GPIO_NUM_2;
static_assert(HX711_DATA == DATA && HX711_CLOCK == CLOCK,
              "Update RTC channels and clock pad registers when changing HX711 pins");
constexpr int DATA_BIT = RTC_GPIO_IN_NEXT_S + RTCIO_GPIO1_CHANNEL;
constexpr int CLOCK_BIT = RTC_GPIO_OUT_DATA_S + RTCIO_GPIO2_CHANNEL;
constexpr uint32_t POLL_US = 125000;  // Allow a 10 SPS HX711 to convert.
constexpr uint16_t CONFIRMATIONS = 9;
// Nine samples span eight intervals. Match the awake controller's settling time.
static_assert((CONFIRMATIONS - 1) * POLL_US == SETTLE_MS * 1000);
constexpr uint16_t MISS_LIMIT = 16;
constexpr int32_t SIGN_BIT = 1 << 23;
constexpr uint32_t MAX_COUNT = (1 << 24) - 1;
bool enabledThisBoot = false;

// Word offsets within the IDF ULP reservation. Keep the counters before
// the program so they cannot overlap its instructions or RTC_DATA_ATTR.
enum Word { DIRECTION, STREAK, MISSES, LAST_LOW, LAST_HIGH, ANCHOR_LOW, ANCHOR_HIGH, ENTRY };
enum Label { ReadBit, CheckMin, CheckMax, Valid, CheckUpper, Unchanged,
             Lower, Higher, Candidate, Borrow, Offset, Carry, Compare, Count,
             Restart, Missing, Wake, Done };

bool configurePins() {
  return rtc_gpio_init(DATA) == ESP_OK &&
         rtc_gpio_set_direction(DATA, RTC_GPIO_MODE_INPUT_ONLY) == ESP_OK &&
         rtc_gpio_pulldown_dis(DATA) == ESP_OK &&
         rtc_gpio_pullup_en(DATA) == ESP_OK &&
         rtc_gpio_hold_en(DATA) == ESP_OK &&
         rtc_gpio_init(CLOCK) == ESP_OK &&
         rtc_gpio_set_level(CLOCK, 0) == ESP_OK &&
         rtc_gpio_set_direction(CLOCK, RTC_GPIO_MODE_OUTPUT_ONLY) == ESP_OK &&
         rtc_gpio_hold_en(CLOCK) == ESP_OK;
}

// Each positive edge shifts one bit out. Keep PD_SCK high for a few
// ULP cycles, well below the HX711's 60 us power-down interval.
#define HX711_PULSE() \
  I_WR_REG_BIT(RTC_GPIO_OUT_W1TS_REG, CLOCK_BIT, 1), \
  I_DELAY(8), \
  I_WR_REG_BIT(RTC_GPIO_OUT_W1TC_REG, CLOCK_BIT, 1)

bool loadMonitor(uint32_t lower, uint32_t upper, uint32_t stabilityCounts) {
  const uint16_t lowerHigh = lower >> 16, lowerLow = lower & 0xffff;
  const uint16_t upperHigh = upper >> 16, upperLow = upper & 0xffff;
  const uint16_t stabilityHigh = stabilityCounts >> 16, stabilityLow = stabilityCounts & 0xffff;
  const uint16_t spanHigh = (2 * stabilityCounts) >> 16, spanLow = (2 * stabilityCounts) & 0xffff;
  const ulp_insn_t program[] = {
      // The S3 gates the RTC IO clock between ULP runs. DOUT stays held
      // as an input. Release the clock output only for a complete frame.
      I_WR_REG_BIT(SENS_SAR_PERI_CLK_GATE_CONF_REG, SENS_IOMUX_CLK_EN_S, 1),
      I_MOVI(R3, 0),
      I_RD_REG(RTC_GPIO_IN_REG, DATA_BIT, DATA_BIT),
      M_BG(Missing, 0),
      I_WR_REG_BIT(RTC_GPIO_OUT_W1TC_REG, CLOCK_BIT, 1),
      I_WR_REG_BIT(RTC_GPIO_ENABLE_W1TS_REG, RTC_GPIO_ENABLE_W1TS_S + RTCIO_GPIO2_CHANNEL, 1),
      I_WR_REG_BIT(RTC_IO_TOUCH_PAD2_REG, RTC_IO_TOUCH_PAD2_MUX_SEL_S, 1),
      I_WR_REG_BIT(RTC_CNTL_PAD_HOLD_REG, RTC_CNTL_TOUCH_PAD2_HOLD_S, 0),

      // Read MSB first into R2:R1 (8 + 16 bits). R3 counts down to zero,
      // then doubles as the base address for the counters.
      I_MOVI(R1, 0),
      I_MOVI(R2, 0),
      I_MOVI(R3, 24),
      M_LABEL(ReadBit),
      I_LSHI(R2, R2, 1),
      I_RSHI(R0, R1, 15),
      I_ORR(R2, R2, R0),
      I_LSHI(R1, R1, 1),
      HX711_PULSE(),
      I_RD_REG(RTC_GPIO_IN_REG, DATA_BIT, DATA_BIT),
      I_ORR(R1, R1, R0),
      I_SUBI(R0, R3, 1),
      I_MOVR(R3, R0),
      M_BG(ReadBit, 0),
      HX711_PULSE(),  // Pulse 25 selects channel A, gain 128.
      I_WR_REG_BIT(RTC_CNTL_PAD_HOLD_REG, RTC_CNTL_TOUCH_PAD2_HOLD_S, 1),
      I_RD_REG(RTC_GPIO_IN_REG, DATA_BIT, DATA_BIT),
      M_BE(Missing, 0),  // DOUT must have returned high.

      // Reject clipped conversions just as pollScale() does when awake.
      I_MOVR(R0, R2),
      M_BE(CheckMin, 0x80),
      M_BE(CheckMax, 0x7f),
      M_BX(Valid),
      M_LABEL(CheckMin),
      I_MOVR(R0, R1),
      M_BE(Missing, 0x0000),
      M_BX(Valid),
      M_LABEL(CheckMax),
      I_MOVR(R0, R1),
      M_BE(Missing, 0xffff),
      M_LABEL(Valid),
      I_ST(R3, R3, MISSES),

      // Flip the sign bit to compare the full signed 24-bit reading with
      // the inclusive quiet interval using only unsigned 16-bit branches.
      I_ADDI(R2, R2, 128),
      I_ANDI(R2, R2, 255),
      I_ST(R2, R3, LAST_HIGH),
      I_ST(R1, R3, LAST_LOW),
      I_MOVR(R0, R2),
      M_BL(Lower, lowerHigh),
      M_BG(CheckUpper, lowerHigh),
      I_MOVR(R0, R1),
      M_BL(Lower, lowerLow),
      I_MOVR(R0, R2),
      M_LABEL(CheckUpper),
      M_BG(Higher, upperHigh),
      M_BL(Unchanged, upperHigh),
      I_MOVR(R0, R1),
      M_BG(Higher, upperLow),
      M_LABEL(Unchanged),
      I_ST(R3, R3, DIRECTION),
      I_ST(R3, R3, STREAK),
      I_HALT(),

      // The first outside sample anchors a candidate. Every following one
      // must remain on that side AND close to the anchor, not just its neighbor.
      M_LABEL(Lower),
      I_MOVI(R0, 1),
      M_BX(Candidate),
      M_LABEL(Higher),
      I_MOVI(R0, 2),
      M_LABEL(Candidate),
      I_LD(R1, R3, DIRECTION),
      I_ST(R0, R3, DIRECTION),
      I_SUBR(R0, R1, R0),
      M_BG(Restart, 0),

      // Test 0 <= sample - anchor + tolerance <= 2*tolerance. Keep the
      // full difference in R2:R1. A negative result wraps above the span.
      I_LD(R0, R3, ANCHOR_HIGH),
      I_SUBR(R2, R2, R0),
      I_LD(R1, R3, LAST_LOW),
      I_LD(R0, R3, ANCHOR_LOW),
      I_SUBR(R1, R1, R0),
      M_BXF(Borrow),
      M_BX(Offset),
      M_LABEL(Borrow),
      I_SUBI(R2, R2, 1),
      M_LABEL(Offset),
      I_ADDI(R2, R2, stabilityHigh),
      I_ADDI(R1, R1, stabilityLow),
      M_BXF(Carry),
      M_BX(Compare),
      M_LABEL(Carry),
      I_ADDI(R2, R2, 1),
      M_LABEL(Compare),
      I_MOVR(R0, R2),
      M_BG(Restart, spanHigh),
      M_BL(Count, spanHigh),
      I_MOVR(R0, R1),
      M_BG(Restart, spanLow),
      M_LABEL(Count),
      I_LD(R0, R3, STREAK),
      I_ADDI(R0, R0, 1),
      I_ST(R0, R3, STREAK),
      M_BL(Done, CONFIRMATIONS),
      M_BX(Wake),
      M_LABEL(Restart),
      I_LD(R0, R3, LAST_LOW),
      I_ST(R0, R3, ANCHOR_LOW),
      I_LD(R0, R3, LAST_HIGH),
      I_ST(R0, R3, ANCHOR_HIGH),
      I_MOVI(R0, 1),
      I_ST(R0, R3, STREAK),
      I_HALT(),
      M_LABEL(Missing),
      I_ST(R3, R3, DIRECTION),
      I_ST(R3, R3, STREAK),
      I_LD(R0, R3, MISSES),
      I_ADDI(R0, R0, 1),
      I_ST(R0, R3, MISSES),
      M_BL(Done, MISS_LIMIT),

      M_LABEL(Wake),
      I_RD_REG(RTC_CNTL_LOW_POWER_ST_REG, RTC_CNTL_RDY_FOR_WAKEUP_S, RTC_CNTL_RDY_FOR_WAKEUP_S),
      M_BE(Done, 0),  // Never spin if a button has already woken the CPU.
      I_WAKE(),
      I_END(),
      M_LABEL(Done),
      I_HALT(),
  };
  // IDF checks the RTC reservation after removing label and branch tokens.
  // The macro array in main RAM is larger than the actual ULP program.
  size_t words = sizeof(program) / sizeof(program[0]);
  const esp_err_t result = ulp_process_macros_and_load(ENTRY, program, &words);
  return result == ESP_OK && (ENTRY + words) * sizeof(uint32_t) <= CONFIG_ULP_COPROC_RESERVE_MEM;
}
#undef HX711_PULSE
}  // namespace

bool armRowUlp(int32_t rawBaseline, uint32_t thresholdCounts, uint32_t stabilityCounts) {
  if (enabledThisBoot || rawBaseline < -SIGN_BIT || rawBaseline >= SIGN_BIT ||
      thresholdCounts == 0 || thresholdCounts > MAX_COUNT || stabilityCounts >= thresholdCounts) return false;
  const uint32_t center = rawBaseline + SIGN_BIT;
  const uint32_t radius = thresholdCounts - 1;
  const uint32_t lower = center > radius ? center - radius : 0;
  const uint32_t upper = center + radius < MAX_COUNT ? center + radius : MAX_COUNT;
  if ((lower == 0 && upper == MAX_COUNT) || !loadMonitor(lower, upper, stabilityCounts)) return false;
  for (int i = 0; i < ENTRY; ++i) RTC_SLOW_MEM[i] = 0;
  if (configurePins() && ulp_set_wakeup_period(0, POLL_US) == ESP_OK &&
      esp_sleep_enable_ulp_wakeup() == ESP_OK) {
    enabledThisBoot = true;
    if (ulp_run(ENTRY) == ESP_OK) return true;
  }
  stopRowUlp();
  return false;
}

void stopRowUlp() {
  ulp_timer_stop();
  // The timer stops future starts only. Allow an in-flight 25-pulse frame
  // to finish before switching the two pads back to the digital mux.
  esp_rom_delay_us(1000);
  // IDF clears the wake configuration at boot, even if the ULP is running.
  if (enabledThisBoot) {
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ULP);
    enabledThisBoot = false;
  }
  rtc_gpio_hold_dis(CLOCK);
  rtc_gpio_hold_dis(DATA);
  rtc_gpio_deinit(CLOCK);
  rtc_gpio_deinit(DATA);
}

bool rowUlpSensorFault() {
  return (RTC_SLOW_MEM[MISSES] & 0xffff) >= MISS_LIMIT;
}

int32_t rowUlpTriggerRaw() {
  const uint32_t biased = ((RTC_SLOW_MEM[LAST_HIGH] & 0xff) << 16) | (RTC_SLOW_MEM[LAST_LOW] & 0xffff);
  return static_cast<int32_t>(biased) - SIGN_BIT;
}

#else
bool armRowUlp(int32_t, uint32_t, uint32_t) { return false; }
void stopRowUlp() {}
bool rowUlpSensorFault() { return false; }
int32_t rowUlpTriggerRaw() { return 0; }
#endif
