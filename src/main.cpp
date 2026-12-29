#include <Arduino.h>
#include <Matter.h>
#include <Preferences.h>
#include <atomic>
#include <app/server/Server.h>
#include <app/clusters/time-synchronization-server/DefaultTimeSyncDelegate.h>
#include <app/clusters/time-synchronization-server/time-synchronization-cluster.h>
#include <esp_sntp.h>
#include <esp_wifi.h>
#include <esp_heap_caps.h>
#if CONFIG_IDF_TARGET_ESP32C5
#include <mbedtls/platform.h>
#endif
#include <platform/CHIPDeviceLayer.h>
#include "config.h"
#include "core.h"
#include "display.h"
#include "firmware_update.h"
#include "weather.h"
#include "matter_light.h"
#include "sendspin_stars.h"

#if !CONFIG_ENABLE_CHIPOBLE || !CHIP_DEVICE_CONFIG_ENABLE_WIFI_STATION
#error This target requires Matter-over-Wi-Fi with BLE commissioning.
#endif

using namespace lamp;
static LampLight light;
static SendspinDefault visualizer;
static uint8_t currentVisualizer;
static Preferences prefs;
static State state;
static uint16_t switchEndpoint;

namespace timeSync = chip::app::Clusters::TimeSynchronization;

static bool configureRoot() {
  auto *root = esp_matter::endpoint::get(esp_matter::node::get(), 0);
  if (!root) return false;
  // The C6 SDK also supports Thread, but this product commissions over Wi-Fi.
  auto *threadDiagnostics = esp_matter::cluster::get(root, chip::app::Clusters::ThreadNetworkDiagnostics::Id);
  if (threadDiagnostics && esp_matter::cluster::destroy(threadDiagnostics) != ESP_OK) return false;
  if (esp_matter::cluster::get(root, timeSync::Id)) return true;
  static timeSync::DefaultTimeSyncDelegate delegate;
  esp_matter::cluster::time_synchronization::config_t config;
  config.delegate = &delegate;
  return esp_matter::cluster::time_synchronization::create(root, &config, esp_matter::CLUSTER_FLAG_SERVER);
}

static std::atomic<bool> fallbackTimeReceived{false};
static void reportFallbackTime(intptr_t) {
  constexpr uint64_t matterEpochUnixSeconds = 946684800;
  const auto now = time(nullptr);
  if (now < 1704067200) return;
  auto &server = timeSync::TimeSynchronizationServer::Instance();
  auto error = server.SetUTCTime(0, (uint64_t(now) - matterEpochUnixSeconds) * 1000000,
                                timeSync::GranularityEnum::kSecondsGranularity,
                                timeSync::TimeSourceEnum::kNonMatterSNTP);
  if (error != CHIP_NO_ERROR) Serial.printf("TimeSync fallback report failed: %s\n", chip::ErrorStr(error));
}

static bool beginSwitch() {
  namespace feature = esp_matter::cluster::switch_cluster::feature;
  esp_matter::endpoint::generic_switch::config_t config;
  config.switch_cluster.feature_flags = feature::momentary_switch::get_id()
    | feature::momentary_switch_release::get_id()
    | feature::momentary_switch_long_press::get_id()
    | feature::momentary_switch_multi_press::get_id();
  auto *endpoint = esp_matter::endpoint::generic_switch::create(
      esp_matter::node::get(), &config, 0, nullptr);
  if (!endpoint) return false;
  switchEndpoint = esp_matter::endpoint::get_id(endpoint);
  return true;
}

static void reportSwitch(intptr_t arg) {
  namespace events = esp_matter::cluster::switch_cluster::event;
  namespace sw = chip::app::Clusters::Switch;
  const auto press = static_cast<Press>(arg);
  if (press == Press::Down || press == Press::DownAgain ||
      press == Press::ShortRelease || press == Press::LongRelease) {
    auto position = esp_matter_uint8(press == Press::Down || press == Press::DownAgain ? 1 : 0);
    esp_matter::attribute::update(switchEndpoint, sw::Id, sw::Attributes::CurrentPosition::Id, &position);
  }
  switch (press) {
    case Press::Down: events::send_initial_press(switchEndpoint, 1); break;
    case Press::DownAgain: events::send_multi_press_ongoing(switchEndpoint, 1, 2); break;
    case Press::ShortRelease: events::send_short_release(switchEndpoint, 1); break;
    case Press::Long: events::send_long_press(switchEndpoint, 1); break;
    case Press::LongRelease: events::send_long_release(switchEndpoint, 1); break;
    case Press::Short: events::send_multi_press_complete(switchEndpoint, 1, 1); break;
    case Press::Double: events::send_multi_press_complete(switchEndpoint, 1, 2); break;
    default: break;
  }
}

static Button button;
static QueueHandle_t lightChanges, modeChanges;
struct LightChange { bool on; uint8_t brightness; };
static std::atomic<bool> pairing{false}, pairingError{false};
static char pairingText[64] = {};
static bool settingsDirty = false;
static uint32_t settingsChanged = 0, pairingStarted = 0;

static void showPairing() {
  const String code = Matter.getManualPairingCode();
  if (code.length() == 11) {
    snprintf(pairingText, sizeof(pairingText), "PAIR %.4s-%.3s-%.4s   ",
             code.c_str(), code.c_str() + 4, code.c_str() + 7);
  } else {
    snprintf(pairingText, sizeof(pairingText), "PAIR %s   ", code.c_str());
  }
  pairingStarted = millis();
  Serial.printf("Matter manual pairing code: %s\nQR code: %s\n",
                Matter.getManualPairingCode().c_str(), Matter.getOnboardingQRCodeUrl().c_str());
}
// All commissioning manager / fabric table operations run on the CHIP thread.
static void openPairing(intptr_t) {
  auto &server = chip::Server::GetInstance();
  bool hasFabric = server.GetFabricTable().FabricCount() > 0;
  auto &manager = server.GetCommissioningWindowManager();
  if (!manager.IsCommissioningWindowOpen()) {
    auto advertisement = hasFabric ? chip::CommissioningWindowAdvertisement::kDnssdOnly
                                   : chip::CommissioningWindowAdvertisement::kAllSupported;
    CHIP_ERROR err = manager.OpenBasicCommissioningWindow(chip::System::Clock::Seconds16(300), advertisement);
    if (err != CHIP_NO_ERROR) {
      pairingError.store(true);
      Serial.printf("Could not open commissioning window: %s\n", chip::ErrorStr(err));
      return;
    }
  }
  pairing.store(true);
}
static void readInitialPairing(intptr_t) {
  auto &server = chip::Server::GetInstance();
  if (server.GetFabricTable().FabricCount() == 0) openPairing(0);
  pairing.store(server.GetCommissioningWindowManager().IsCommissioningWindowOpen());
  // The SDK can restore nonvolatile attributes independently of our delayed
  // preference writes. Read the actual server state after startup.
  using namespace chip::app::Clusters;
  esp_matter_attr_val_t value;
  if (light.getAttributeVal(BooleanStateConfiguration::Id,
                            BooleanStateConfiguration::Attributes::CurrentSensitivityLevel::Id, &value)) {
    if (sendspinSetSensitivity(value.val.u8))
      Serial.printf("Sendspin Matter sensitivity: %u\n", value.val.u8);
  }
  if (visualizer.getAttributeVal(ModeSelect::Id, ModeSelect::Attributes::CurrentMode::Id, &value)) {
    visualizer.attributeChangeCB(visualizer.getEndPointId(), ModeSelect::Id,
                                 ModeSelect::Attributes::CurrentMode::Id, &value);
    Serial.printf("Sendspin default endpoint %u: %s\n", visualizer.getEndPointId(),
                  visualizer.choice() ? "Circles" : "Stars");
  }
  LightChange initial{light.getOnOff(), light.getBrightness()};
  if (light.getAttributeVal(OnOff::Id, OnOff::Attributes::OnOff::Id, &value)) {
    initial.on = value.val.b;
    light.setOnOff(initial.on);
  }
  if (light.getAttributeVal(LevelControl::Id, LevelControl::Attributes::CurrentLevel::Id, &value)) {
    initial.brightness = value.val.u8;
    light.setBrightness(initial.brightness);
  }
  xQueueOverwrite(lightChanges, &initial);
  if (light.getAttributeVal(ModeSelect::Id, ModeSelect::Attributes::CurrentMode::Id, &value)) {
    if (value.val.u8 >= MODE_COUNT) { value.val.u8 = 0; light.setMode(Mode::BigClock); }
    Mode mode = static_cast<Mode>(value.val.u8);
    xQueueOverwrite(modeChanges, &mode);
  }
}
static void markDirty() { settingsDirty = true; settingsChanged = millis(); }
static void applyLocalState(const State &next) {
  intptr_t desired = (static_cast<unsigned>(next.mode) << 1) | next.on;
  auto error = chip::DeviceLayer::PlatformMgr().ScheduleWork([](intptr_t desired) {
    Mode mode = static_cast<Mode>(desired >> 1);
    if (!light.setMode(mode) || !light.setOnOff(desired & 1))
      Serial.println("Could not report local state to Matter");
  }, desired);
  if (error == CHIP_NO_ERROR) { state = next; markDirty(); }
  else Serial.println("Could not schedule local state update");
}
// A saved time is only a display estimate. Leave the system clock alone so
// Matter TimeSync and HTTPS never mistake the estimate for synchronized UTC.
static time_t lastDisplayUtc = 0;
static int64_t displayAnchorUs = 0;
static int64_t nextClockSaveUs = 0;

static void rememberDisplayTime(time_t systemUtc) {
  lastDisplayUtc = systemUtc;
  displayAnchorUs = esp_timer_get_time();
  if (displayAnchorUs >= nextClockSaveUs) {
    constexpr int64_t saveIntervalUs = 3600LL * 1000000;
    nextClockSaveUs = displayAnchorUs + saveIntervalUs;
    prefs.putLong64("clock-utc", systemUtc);
  }
}

static bool estimatedLocalTime(tm &local) {
  const int64_t monotonicUs = esp_timer_get_time();
  if (lastDisplayUtc < 1704067200) return false;
  const time_t shown = lastDisplayUtc + (monotonicUs - displayAnchorUs) / 1000000;
  return localtime_r(&shown, &local) != nullptr;
}

static bool validTime(tm &local, time_t &now) {
  now = time(nullptr);
  return now >= 1704067200 && localtime_r(&now, &local);
}
static void scroll(Frame &frame, const char *message, uint32_t elapsed, uint32_t msPerPixel = 110) {
  unsigned width = strlen(message) * 4;
  int x = 16 - int((elapsed / msPerPixel) % (width + 16));
  text(frame, message, x, 5);
}

#if CONFIG_IDF_TARGET_ESP32C5
static void *c5TlsCalloc(size_t count, size_t size) {
  if (size && count > SIZE_MAX / size) return nullptr;
  // Keep TLS allocations, including certificate verification, in PSRAM
  // so Wi-Fi, Matter, and the Sendspin tasks can share internal SRAM.
  if (psramFound()) {
    if (auto *buffer = heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))
      return buffer;
  }
  return heap_caps_calloc(count, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
#endif

// Matter preserves an existing AP when it enables the station. Select STA
// before the first radio start, including on OTA boots with saved APSTA mode.
static esp_err_t prepareStationWiFi() {
  wifi_mode_t mode;
  esp_err_t err = esp_wifi_get_mode(&mode);
  if (err == ESP_ERR_WIFI_NOT_INIT) {
    // The first initializer owns the buffers. Match Arduino Matter 3.3.12.
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.static_rx_buf_num = 4;
    cfg.dynamic_rx_buf_num = 8;
    cfg.tx_buf_type = 1;
    cfg.static_tx_buf_num = 0;
    cfg.dynamic_tx_buf_num = 8;
    if (cfg.cache_tx_buf_num < 4) cfg.cache_tx_buf_num = 4;
    cfg.rx_ba_win = 6;
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) return err;
    err = esp_wifi_get_mode(&mode);
  }
  if (err != ESP_OK || mode == WIFI_MODE_STA) return err;
  return esp_wifi_set_mode(WIFI_MODE_STA);
}

void setup() {
  Serial.begin(115200);
  const uint32_t serialWait = millis();
  while (!Serial && uint32_t(millis() - serialWait) < 1500) delay(10);
  Serial.println("OBEGRANSAD " ARDUINO_BOARD ": starting");
#if CONFIG_IDF_TARGET_ESP32C6
  // XIAO ESP32C6 RF switch: enable power and select the onboard antenna.
  pinMode(WIFI_ENABLE, OUTPUT);
  digitalWrite(WIFI_ENABLE, LOW);
  pinMode(WIFI_ANT_CONFIG, OUTPUT);
  digitalWrite(WIFI_ANT_CONFIG, LOW);
#endif
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  displayBegin();
  Serial.println("Display initialized");
#if CONFIG_IDF_TARGET_ESP32C5
  if (psramFound()) {
    const auto error = mbedtls_platform_set_calloc_free(c5TlsCalloc, heap_caps_free);
    if (error != 0) Serial.printf("Could not configure C5 TLS allocator: %d\n", error);
  }
#endif
  if (!prefs.begin("c6-lamp", false)) {
    Serial.println("Fatal: could not open settings storage");
    while (true) delay(1000);
  }
  uint8_t mode = prefs.getUChar("mode", 0);
  if (mode < MODE_COUNT) state.mode = static_cast<Mode>(mode);
  state.on = prefs.getBool("on", true);
  state.brightness = prefs.getUChar("brightness", 64);
  lightChanges = xQueueCreate(1, sizeof(LightChange));
  modeChanges = xQueueCreate(1, sizeof(Mode));
  if (!lightChanges || !modeChanges || !weatherBegin() || !sendspinStarsBegin()) {
    Serial.println("Fatal: unable to allocate worker queues/task");
    while (true) delay(1000);
  }
  // Callbacks only enqueue state. SPI, drawing and flash writes stay in loop().
  light.onChange([](bool on, uint8_t brightness) {
    LightChange change{on, brightness};
    xQueueOverwrite(lightChanges, &change);
    return true;
  });
  Matter.onEvent([](matterEvent_t event, const chip::DeviceLayer::ChipDeviceEvent *) {
    if (event == MATTER_COMMISSIONING_WINDOW_OPEN) pairing.store(true);
    if (event == MATTER_COMMISSIONING_WINDOW_CLOSED) pairing.store(false);
    if (event == MATTER_COMMISSIONING_COMPLETE) pairing.store(false);
  });
  currentVisualizer = prefs.getUChar("viz", 0);
  if (!Matter.setVendorName(LAMP_VENDOR_NAME) || !Matter.setProductName(LAMP_PRODUCT_NAME)) {
    Serial.println("Could not set Matter vendor or product name");
  }
  if (!Matter.selectNetwork(MATTER_NETWORK_WIFI) ||
      !light.beginWithModes(state, [](Mode mode) { xQueueOverwrite(modeChanges, &mode); }) ||
      !configureRoot() || !beginSwitch() || !visualizer.begin(currentVisualizer)) {
    Serial.println("Fatal: Matter endpoint creation failed");
    while (true) delay(1000);
  }
  Serial.println("Matter root configured: Wi-Fi, TimeSync, no Thread diagnostics");
  // BLE commissioning supplies Wi-Fi credentials, without an AP or web console.
  const esp_err_t wifiError = prepareStationWiFi();
  if (wifiError != ESP_OK) {
    Serial.printf("Fatal: station-only Wi-Fi setup failed: %s\n", esp_err_to_name(wifiError));
    while (true) delay(1000);
  }
  Matter.begin();
  firmwareUpdateBegin();
  if (chip::DeviceLayer::PlatformMgr().ScheduleWork(readInitialPairing, 0) != CHIP_NO_ERROR)
    pairingError.store(true);
  lastDisplayUtc = static_cast<time_t>(prefs.getLong64("clock-utc", 0));
  setenv("TZ", TIMEZONE, 1);
  tzset();
  showPairing();
  Serial.println("Firmware ready");
}

void loop() {
  const uint32_t now = millis();
  // USB status makes a board testable even if its early boot output was missed.
  static uint32_t lastStatus = 0;
  if (Serial && uint32_t(now - lastStatus) >= 30000) {
    lastStatus = now;
    wifi_mode_t wifiMode;
    if (esp_wifi_get_mode(&wifiMode) == ESP_OK) {
      wifi_ap_record_t station{};
      Serial.printf("Wi-Fi: mode=%u station_connected=%u\n", unsigned(wifiMode),
                    unsigned(esp_wifi_sta_get_ap_info(&station) == ESP_OK));
    }
    const auto refresh = displayTiming();
    Serial.printf("Display: frames=%u busy_skips=%u max_gap_us=%u static_holds=%u\n",
                  refresh.frames, refresh.busySkips, refresh.maxGapUs, refresh.staticHolds);
    Serial.printf("Ready: mode=%u on=%u brightness=%u pairing=%u network=%u time=%u free_heap=%u\n",
                  static_cast<unsigned>(state.mode), state.on, state.brightness,
                  pairing.load(), weatherNetworkReady(), time(nullptr) >= 1704067200, ESP.getFreeHeap());
    constexpr auto internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    Serial.printf("Memory: free_internal=%u min_internal=%u largest_internal=%u free_psram=%u\n",
                  unsigned(heap_caps_get_free_size(internal)), unsigned(heap_caps_get_minimum_free_size(internal)),
                  unsigned(heap_caps_get_largest_free_block(internal)), ESP.getFreePsram());
    sendspinStarsDiagnostics();
  }
  LightChange change;
  if (xQueueReceive(lightChanges, &change, 0) == pdTRUE) {
    if (state.on != change.on || state.brightness != change.brightness) {
      state.on = change.on;
      state.brightness = change.brightness;
      markDirty();
    }
  }
  Mode selected;
  if (xQueueReceive(modeChanges, &selected, 0) == pdTRUE && state.mode != selected) {
    state.mode = selected;
    markDirty();
  }
  const uint8_t viz = visualizer.choice();
  if (viz != currentVisualizer) {
    currentVisualizer = viz;
    if (!prefs.putUChar("viz", viz)) Serial.println("Could not save Sendspin default");
  }
  const bool playing = sendspinStarsPlaying();
  static bool wasPlaying = false;
  // Switch once per playback session so a manual choice stays usable mid-song.
  if (!pairing.load() && playing && !wasPlaying) {
    State next = state;
    next.on = true;
    next.mode = playbackMode(viz);
    applyLocalState(next);
  }
  const bool playbackStopped = wasPlaying && !playing;
  wasPlaying = playing;
  const bool starsActive = state.on && (state.mode == Mode::SendspinStars || state.mode == Mode::SendspinCircles) && !pairing.load();
  static bool wasStarsActive = false;
  static uint32_t lastStarsUse = 0;
  if (starsActive) {
    if (!wasStarsActive || playing) lastStarsUse = now;
    if (uint32_t(now - lastStarsUse) >= 600000) {
      State next = state;
      next.mode = Mode::SmallClock;
      applyLocalState(next);
    }
  }
  wasStarsActive = starsActive;
  const bool updating = firmwareUpdateBusy();
  sendspinStarsEnable(!pairing.load() && !updating);
  weatherEnable(!pairing.load() && !updating);
  firmwareUpdatePoll();
  sendspinStarsPoll();
  Press press = button.update(digitalRead(PIN_BUTTON) == LOW, now);
  if (press != Press::None && press != Press::Reset &&
      chip::DeviceLayer::PlatformMgr().ScheduleWork(reportSwitch, static_cast<intptr_t>(press)) != CHIP_NO_ERROR)
    Serial.println("Could not report button event to Matter");
  if (press == Press::Reset && !updating) {
    if (chip::DeviceLayer::PlatformMgr().ScheduleWork(
        [](intptr_t) { Matter.decommission(); }, 0) != CHIP_NO_ERROR)
      Serial.println("Could not schedule Matter reset");
  } else if (press == Press::Short && !pairing.load()) {
    if (!firmwareUpdateApproveAccess()) {
      State next = state;
      next.next();
      applyLocalState(next);
    }
  }
  // USB-only diagnostic shortcut for native-client memory and pairing tests.
  // The normal controls remain the button and Matter Mode Select.
  if (Serial.available()) {
    char command = Serial.read();
#if CONFIG_IDF_TARGET_ESP32C5
    if (command == 'u') firmwareUpdatePrintAccess();
#endif
    if (!pairing.load() && (command == 's' || command == 'c' || command == 'w')) {
      State next = state; next.on = true;
      next.mode = command == 's' ? Mode::SendspinStars : command == 'w' ? Mode::Weather : Mode::BigClock;
      applyLocalState(next);
      Serial.printf("USB mode request: %s\n", command == 's' ? "Sendspin Stars" : command == 'w' ? "Weather" : "Big Clock");
    }
  }
  if (pairingError.exchange(false)) Serial.println("Pairing window unavailable; existing pairing retained");
  // Debounce flash writes when a controller sends many brightness steps.
  if (settingsDirty && uint32_t(now - settingsChanged) >= 2000) {
    prefs.putUChar("mode", static_cast<uint8_t>(state.mode));
    prefs.putBool("on", state.on);
    prefs.putUChar("brightness", state.brightness);
    settingsDirty = false;
  }
  tm local{}; time_t utc;
  bool timeReady = validTime(local, utc);
  if (timeReady) rememberDisplayTime(utc);
  const bool networkReady = weatherNetworkReady();
  static bool hadNetwork = false, fallbackStarted = false, reportedTime = false;
  static uint32_t networkSince = 0;
  if (networkReady && !hadNetwork) networkSince = now;
  // Give the commissioner first chance to set UTC through TimeSync.
  if (networkReady && !pairing.load() && !timeReady && !fallbackStarted &&
      uint32_t(now - networkSince) >= 10000) {
    sntp_set_time_sync_notification_cb([](timeval *) { fallbackTimeReceived.store(true); });
    configTzTime(TIMEZONE, NTP_SERVER, NTP_BACKUP_SERVER, NTP_SECOND_BACKUP_SERVER);
    fallbackStarted = true;
    Serial.println("Awaiting Matter UTC timed out; trying SNTP once");
  }
  if (fallbackStarted && (timeReady || !networkReady)) {
    esp_sntp_stop();
    fallbackStarted = false;
    if (fallbackTimeReceived.exchange(false))
      chip::DeviceLayer::PlatformMgr().ScheduleWork(reportFallbackTime, 0);
  }
  hadNetwork = networkReady;
  if (timeReady && !reportedTime) {
    reportedTime = true;
    Serial.printf("Time ready: %04d-%02d-%02d %02d:%02d\n", local.tm_year + 1900,
                  local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min);
  }
  static bool wasWeatherSelected = false;
  static bool weatherRefreshPending = false;
  static uint32_t weatherAttempt = 0;
  const bool weatherSelected = state.on && state.mode == Mode::Weather;
  if (weatherSelected && !wasWeatherSelected) {
    weatherRefreshPending = true;
    Serial.println("Weather refresh requested: entered Weather mode");
  }
  if (playbackStopped) {
    weatherRefreshPending = true;
    Serial.println("Weather refresh requested: Sendspin playback stopped");
  }
  wasWeatherSelected = weatherSelected;

  const auto lastWeather = weatherReading();
  const bool refreshDue = !lastWeather.valid ||
      int32_t(lastWeather.updated - weatherAttempt) < 0 ||
      uint32_t(now - lastWeather.updated) >= WEATHER_INTERVAL_MS;
  if (timeReady && !pairing.load() && !weatherBusy() && !updating &&
      (weatherRefreshPending ||
       (weatherSelected && refreshDue && uint32_t(now - weatherAttempt) >= 15000))) {
    weatherRefreshPending = false;
    weatherAttempt = now;
    weatherRequest();
  }
  static uint32_t rendered = 0;
  const uint32_t frameInterval = state.mode == Mode::SendspinCircles ? 25 : 50;
  if (uint32_t(now - rendered) >= frameInterval) {
    rendered = now;
    Frame frame;
    const bool pairingVisible = pairing.load();
    char sendspinCode[8];
    const bool sendspinPairing = !pairingVisible && sendspinStarsPairingCode(sendspinCode);
    const char *updateMessage = firmwareUpdateMessage();
    static const char *lastUpdateMessage = nullptr;
    static uint32_t updateMessageStarted = 0;
    if (updateMessage != lastUpdateMessage) {
      updateMessageStarted = now;
      lastUpdateMessage = updateMessage;
    }
    displayBrightness((pairingVisible || sendspinPairing || updateMessage) ? 96 : (state.on ? state.brightness : 0));
    constexpr uint32_t pairingScrollMsPerPixel = 220;
    static bool wasSendspinPairing = false;
    static uint32_t sendspinPairingStarted = 0;
    if (sendspinPairing && !wasSendspinPairing) sendspinPairingStarted = now;
    wasSendspinPairing = sendspinPairing;
    if (pairingVisible) scroll(frame, pairingText, now - pairingStarted, pairingScrollMsPerPixel);
    else if (updateMessage) scroll(frame, updateMessage, now - updateMessageStarted);
    else if (sendspinPairing) {
      char message[24];
      snprintf(message, sizeof(message), "SENDSPIN %s   ", sendspinCode);
      scroll(frame, message, now - sendspinPairingStarted, pairingScrollMsPerPixel);
    } else if (state.on) {
      switch (state.mode) {
        case Mode::BigClock:
        case Mode::SmallClock:
          if (timeReady || estimatedLocalTime(local)) {
            clock(frame, local.tm_hour, local.tm_min, state.mode == Mode::BigClock);
            if (!timeReady) frame.dot(15, 15); // Estimated time until UTC arrives.
          } else {
            text(frame, "SYNC", 0, 5);
          }
          break;
        case Mode::Weather: {
          WeatherReading value = weatherReading();
          if (value.valid) {
            weather(frame, value.temperature, value.code);
            if (DIAGNOSTIC_WEATHER_STATIC)
              for (auto &pixel : frame.pixels) pixel = pixel ? 255 : 0;
          }
          else scroll(frame, "NO WEATHER   ", now);
          break;
        }
        case Mode::SendspinStars:
        case Mode::SendspinCircles:
          sendspinStarsDraw(frame, now, state.mode == Mode::SendspinCircles);
          break;
        case Mode::Moon:
          if (timeReady) {
            const double phase = moonPhase(utc);
            moon(frame, phase,
              DISPLAY_ROTATION % 2 ? PANEL_HEIGHT_CM : PANEL_WIDTH_CM,
              DISPLAY_ROTATION % 2 ? PANEL_WIDTH_CM : PANEL_HEIGHT_CM, MOON_DARK_LEVEL);
            static time_t lastMoonLog = 0;
            if (utc - lastMoonLog >= 60) {
              lastMoonLog = utc;
              Serial.printf("Moon: phase=%.4f illuminated=%.1f%% %s dark_pwm=%u/%u\n",
                            phase, (1 - cos(phase * 2 * PI)) * 50,
                            phase < .5 ? "waxing/right lit" : "waning/left lit", grayDuty(MOON_DARK_LEVEL), GRAY_LEVELS);
            }
          } else text(frame, "--", 4, 5);
          break;

      }
    }
    displayShow(frame);
  }
  delay(5);
}
