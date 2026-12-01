#include <Arduino.h>
#include <Matter.h>
#include <Preferences.h>
#include <atomic>
#include <app/server/Server.h>
#include <platform/CHIPDeviceLayer.h>
#include "config.h"
#include "core.h"
#include "display.h"
#include "weather.h"
#include "matter_light.h"
#include "sendspin_stars.h"

#if !CONFIG_ENABLE_CHIPOBLE || !CHIP_DEVICE_CONFIG_ENABLE_WIFI_STATION
#error This target requires Matter-over-Wi-Fi with BLE commissioning.
#endif

using namespace lamp;
static LampLight light;
static Preferences prefs;
static State state;
static uint16_t switchEndpoint;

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
  snprintf(pairingText, sizeof(pairingText), "PAIR %s   ", Matter.getManualPairingCode().c_str());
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
static bool validTime(tm &local, time_t &now) {
  now = time(nullptr);
  return now >= 1704067200 && localtime_r(&now, &local);
}
static void scroll(Frame &frame, const char *message, uint32_t elapsed, int y = 5) {
  unsigned width = strlen(message) * 4;
  int x = 16 - int((elapsed / 110) % (width + 16));
  text(frame, message, x, y);
}

void setup() {
  Serial.begin(115200);
  const uint32_t serialWait = millis();
  while (!Serial && uint32_t(millis() - serialWait) < 1500) delay(10);
  Serial.println("OBEGRANSAD XIAO ESP32C6: starting");
  // XIAO ESP32C6 RF switch: enable power and select the onboard antenna.
  pinMode(WIFI_ENABLE, OUTPUT);
  digitalWrite(WIFI_ENABLE, LOW);
  pinMode(WIFI_ANT_CONFIG, OUTPUT);
  digitalWrite(WIFI_ANT_CONFIG, LOW);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  displayBegin();
  Serial.println("Display initialized");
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
  if (!light.beginWithModes(state, [](Mode mode) { xQueueOverwrite(modeChanges, &mode); }) || !beginSwitch()) {
    Serial.println("Fatal: Matter endpoint creation failed");
    while (true) delay(1000);
  }
  Serial.println("Matter endpoint initialized; starting network");
  // BLE commissioning supplies Wi-Fi credentials, without an AP or web console.
  Matter.begin();
  if (chip::DeviceLayer::PlatformMgr().ScheduleWork(readInitialPairing, 0) != CHIP_NO_ERROR)
    pairingError.store(true);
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
    const auto refresh = displayTiming();
    Serial.printf("Display: frames=%u busy_skips=%u max_gap_us=%u static_holds=%u\n",
                  refresh.frames, refresh.busySkips, refresh.maxGapUs, refresh.staticHolds);
    Serial.printf("Ready: mode=%u on=%u brightness=%u pairing=%u network=%u time=%u free_heap=%u\n",
                  static_cast<unsigned>(state.mode), state.on, state.brightness,
                  pairing.load(), weatherNetworkReady(), time(nullptr) >= 1704067200, ESP.getFreeHeap());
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
  const bool playing = sendspinStarsPlaying();
  static bool wasPlaying = false;
  // Switch once per playback session so a manual choice stays usable mid-song.
  if (!pairing.load() && playing && !wasPlaying) {
    State next = state;
    next.on = true;
    next.mode = Mode::SendspinStars;
    applyLocalState(next);
  }
  wasPlaying = playing;
  const bool starsActive = state.on && (state.mode == Mode::SendspinStars || state.mode == Mode::SendspinTerrain) && !pairing.load();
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
  sendspinStarsEnable(!pairing.load());
  weatherEnable(!pairing.load() && !playing);
  sendspinStarsPoll();
  Press press = button.update(digitalRead(PIN_BUTTON) == LOW, now);
  if (press != Press::None && press != Press::Reset &&
      chip::DeviceLayer::PlatformMgr().ScheduleWork(reportSwitch, static_cast<intptr_t>(press)) != CHIP_NO_ERROR)
    Serial.println("Could not report button event to Matter");
  if (press == Press::Reset) {
    if (chip::DeviceLayer::PlatformMgr().ScheduleWork(
        [](intptr_t) { Matter.decommission(); }, 0) != CHIP_NO_ERROR)
      Serial.println("Could not schedule Matter reset");
  } else if (press == Press::Short && !pairing.load()) {
    State next = state;
    next.next();
    applyLocalState(next);
  }
  // USB-only diagnostic shortcut for native-client memory and pairing tests.
  // The normal controls remain the button and Matter Mode Select.
  if (Serial.available()) {
    char command = Serial.read();
    if (!pairing.load() && (command == 's' || command == 'c')) {
      State next = state; next.on = true;
      next.mode = command == 's' ? Mode::SendspinStars : Mode::BigClock;
      applyLocalState(next);
      Serial.printf("USB mode request: %s\n", command == 's' ? "Sendspin Stars" : "Big Clock");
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
  const bool networkReady = weatherNetworkReady();
  static bool hadNetwork = false, ntpStarted = false, reportedTime = false;
  static uint32_t ntpAttempt = 0;
  if (networkReady && (!hadNetwork || !ntpStarted ||
      (!timeReady && uint32_t(now - ntpAttempt) >= 60000))) {
    // Start SNTP after Matter's station actually has an IP address, rather
    // than before the network exists. Retry if initial DNS/NTP was unavailable.
    configTzTime(TIMEZONE, NTP_SERVER, NTP_BACKUP_SERVER, NTP_SECOND_BACKUP_SERVER);
    ntpStarted = true; ntpAttempt = now;
    Serial.println("Network ready; synchronizing time");
  }
  hadNetwork = networkReady;
  if (timeReady && !reportedTime) {
    reportedTime = true;
    Serial.printf("Time ready: %04d-%02d-%02d %02d:%02d\n", local.tm_year + 1900,
                  local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min);
  }
  static bool requested = false;
  static uint32_t weatherAttempt = 0;
  if (!starsActive && !sendspinStarsBusy() && timeReady && networkReady &&
      (!requested || ((state.on && state.mode == Mode::Weather) &&
       uint32_t(now - weatherAttempt) >= (weatherReading().valid ? WEATHER_INTERVAL_MS : 60000)))) {
    weatherRequest(); weatherAttempt = now; requested = true;
  }
  static uint32_t rendered = 0;
  if (uint32_t(now - rendered) >= 50) {
    rendered = now;
    Frame frame;
    const bool pairingVisible = pairing.load();
    char sendspinCode[8];
    const bool sendspinPairing = !pairingVisible && sendspinStarsPairingCode(sendspinCode);
    displayBrightness((pairingVisible || sendspinPairing) ? 96 : (state.on ? state.brightness : 0));
    if (pairingVisible) scroll(frame, pairingText, now - pairingStarted);
    else if (sendspinPairing) {
      char message[24];
      snprintf(message, sizeof(message), "SENDSPIN %s   ", sendspinCode);
      scroll(frame, message, now);
    } else if (state.on) {
      switch (state.mode) {
        case Mode::BigClock:
        case Mode::SmallClock:
          if (timeReady) clock(frame, local.tm_hour, local.tm_min, state.mode == Mode::BigClock);
          else text(frame, "--", 4, 5);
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
        case Mode::SendspinTerrain:
          sendspinStarsDraw(frame, now, state.mode == Mode::SendspinTerrain);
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
