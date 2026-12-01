#include <Arduino.h>
#include <SPI.h>
#include <esp_timer.h>
#include <driver/gptimer.h>
#include <soc/spi_struct.h>
#include "config.h"
#include "display.h"
#include "panel_stream.h"

// SPI2 and a priority-3, cache-safe GPTimer interrupt own refresh.
// No FreeRTOS wakeup, SPI mutex, logging or flash access is used in this ISR.
// Hardware CS is the lamp latch: it rises once all 256 bits have shifted.
#if !CONFIG_IDF_TARGET_ESP32C6 && !CONFIG_IDF_TARGET_ESP32C5
#error "This register-level refresh driver supports ESP32-C5 and ESP32-C6."
#endif
#if !CONFIG_GPTIMER_ISR_HANDLER_IN_IRAM
#error "Grayscale refresh requires the SDK cache-safe GPTimer ISR."
#endif
static DRAM_ATTR uint32_t planes[2][lamp::GRAY_LEVELS][8] = {};
static DRAM_ATTR unsigned activeBank = 0;
static DRAM_ATTR unsigned phase = 0;
static DRAM_ATTR bool needsRefresh[2] = {};
static DRAM_ATTR uint32_t frameSerial = 0, latchedSerial = UINT32_MAX;
static portMUX_TYPE frameLock = portMUX_INITIALIZER_UNLOCKED;
static DRAM_ATTR DisplayTiming timing = {};
static DRAM_ATTR uint32_t previousTick = 0;
static gptimer_handle_t renderTimer;
static bool IRAM_ATTR refresh(gptimer_handle_t, const gptimer_alarm_event_data_t *, void *) {
  const uint32_t now = static_cast<uint32_t>(esp_timer_get_time());
  portENTER_CRITICAL_ISR(&frameLock);
  if (previousTick) {
    const uint32_t gap = now - previousTick;
    if (gap > timing.maxGapUs) timing.maxGapUs = gap;
  }
  previousTick = now;
  // Binary clock/alert frames stay latched without repeatedly toggling CLK/DI.
  // Only grayscale images need PWM traffic; send every new static frame once.
  if (!needsRefresh[activeBank] && latchedSerial == frameSerial) {
    ++timing.staticHolds;
    portEXIT_CRITICAL_ISR(&frameLock);
    return false;
  }
  if (GPSPI2.cmd.usr) {
    ++timing.busySkips;
    portEXIT_CRITICAL_ISR(&frameLock);
    return false;
  }
  // Same word/byte ordering used by Arduino's spiWriteNL. All source words
  // are precomputed, aligned and in internal RAM, including while NVS writes.
  for (unsigned word = 0; word < 8; ++word)
    GPSPI2.data_buf[word].val = planes[activeBank][phase][word];
  phase = (phase + 1) & (lamp::GRAY_LEVELS - 1);
  GPSPI2.cmd.update = 1;
  while (GPSPI2.cmd.update) {} // peripheral register synchronization only
  GPSPI2.cmd.usr = 1;        // transfer/latch complete autonomously in ~68 us
  latchedSerial = frameSerial;
  ++timing.frames;
  portEXIT_CRITICAL_ISR(&frameLock);
  return false;
}
void displayBegin() {
  pinMode(PIN_ENABLE, OUTPUT);
  digitalWrite(PIN_ENABLE, HIGH);
  SPI.begin(PIN_CLOCK, -1, PIN_DATA, PIN_LATCH);
  SPI.setHwCs(true);
  SPI.beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
  // The original GPIO latch had microseconds of settling margin. Preserve
  // that margin with hardware CS instead of the former ~100 ns interval.
  GPSPI2.user1.cs_setup_time = 7; // 8 clocks = 2 us at 4 MHz
  GPSPI2.user1.cs_hold_time = 8;  // 8 clocks = 2 us after the final data bit
  uint8_t black[32] = {};
  SPI.writeBytes(black, sizeof(black)); // also establishes a 256-bit SPI length
  SPI.endTransaction();
  // Four OE periods per grayscale slot avoids a low-frequency beat between
  // independent global PWM and per-pixel refresh clocks.
  if (!ledcAttach(PIN_ENABLE, 32000, 8)) {
    Serial.println("Fatal: output-enable PWM initialization failed");
    while (true) delay(1000);
  }
  ledcWrite(PIN_ENABLE, 255);
  gptimer_config_t config = {};
  config.clk_src = GPTIMER_CLK_SRC_DEFAULT;
  config.direction = GPTIMER_COUNT_UP;
  config.resolution_hz = 1000000;
  config.intr_priority = 3;
  ESP_ERROR_CHECK(gptimer_new_timer(&config, &renderTimer));
  gptimer_event_callbacks_t callbacks = {};
  callbacks.on_alarm = refresh;
  ESP_ERROR_CHECK(gptimer_register_event_callbacks(renderTimer, &callbacks, nullptr));
  gptimer_alarm_config_t alarm = {};
  alarm.alarm_count = 125; // 8 kHz slots, 500 Hz full 16-level sequence
  alarm.reload_count = 0;
  alarm.flags.auto_reload_on_alarm = true;
  ESP_ERROR_CHECK(gptimer_set_alarm_action(renderTimer, &alarm));
  ESP_ERROR_CHECK(gptimer_enable(renderTimer));
  ESP_ERROR_CHECK(gptimer_start(renderTimer));
}
void displayBrightness(uint8_t value) {
  static int previous = -1;
  if (previous != value) { ledcWrite(PIN_ENABLE, 255 - value); previous = value; }
}
DisplayTiming displayTiming() {
  portENTER_CRITICAL(&frameLock);
  const auto snapshot = timing;
  portEXIT_CRITICAL(&frameLock);
  return snapshot;
}
void displayShow(const lamp::Frame &frame) {
  static lamp::Frame previous;
  static bool havePrevious = false;
  if (havePrevious && memcmp(previous.pixels, frame.pixels, sizeof(frame.pixels)) == 0) return;
  previous = frame; havePrevious = true;
  const unsigned next = 1 - activeBank; // one producer: loop()
  lamp::panel::encode(frame, planes[next], DISPLAY_ROTATION);
  portENTER_CRITICAL(&frameLock);
  needsRefresh[next] = frame.needsGrayscale();
  activeBank = next;
  ++frameSerial;
  portEXIT_CRITICAL(&frameLock);
}
