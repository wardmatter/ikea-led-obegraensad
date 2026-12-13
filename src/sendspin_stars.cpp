// Keep Arduino convenience macros out of native Sendspin headers.
#define ARDUINOJSON_ENABLE_PROGMEM 0
#define ARDUINOJSON_ENABLE_ARDUINO_STRING 0
#define ARDUINOJSON_ENABLE_ARDUINO_STREAM 0
#define ARDUINOJSON_ENABLE_ARDUINO_PRINT 0
#include <sendspin/client.h>
#include <sendspin/visualizer_role.h>
#include <Arduino.h>
#include <Preferences.h>
#undef DISPLAY
#undef bit
#include <atomic>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_idf_version.h>
#include <esp_wifi.h>
#include <mdns.h>
#include "config.h"
#include "core.h"
#include "starfield.h"
#include "weather.h"
#include "sendspin_stars.h"

#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5,5,2)
#error "Native Sendspin needs ESP-IDF 5.5.2 or newer."
#endif
namespace {
using namespace sendspin;
static std::atomic<bool> wanted{false}, busy{false}, streaming{false}, failed{false};
static std::atomic<uint32_t> lastStreamData{0};
static std::atomic<uint16_t> loudness{0};
static std::atomic<uint32_t> levelEvents{0}, beatEvents{0}, peakEvents{0};
static std::atomic<bool> beatSupported{false};
static QueueHandle_t events;
// Each heavy hit launches a front whose brightness decays as it travels.
constexpr uint32_t rippleSpacingMs = 100;
constexpr uint32_t rippleLifetimeMs = 750;
static std::atomic<uint8_t> sensitivity{SENDSPIN_DEFAULT_SENSITIVITY};
constexpr unsigned rippleCapacity = rippleLifetimeMs / rippleSpacingMs + 1;
static uint32_t rippleStarts[rippleCapacity] = {};
static unsigned rippleCount = 0;
static uint16_t rippleLoudnessBaseline = 0;

static void retireRipples(uint32_t now) {
  while (rippleCount && uint32_t(now - rippleStarts[0]) >= rippleLifetimeMs) {
    --rippleCount;
    for (unsigned i = 0; i < rippleCount; ++i) rippleStarts[i] = rippleStarts[i + 1];
  }
}

static void startRipple(uint32_t now) {
  if (rippleCount && int32_t(now - rippleStarts[rippleCount - 1]) < int32_t(rippleSpacingMs)) return;
  retireRipples(now);
  if (rippleCount < rippleCapacity) rippleStarts[rippleCount++] = now;
}
enum class EventType : uint8_t { Clear, Beat, Loudness, Ripple };
struct Event { uint32_t timestamp; EventType type; bool downbeat; uint16_t level = 0; };
static lamp::Starfield sky;
static portMUX_TYPE codeLock = portMUX_INITIALIZER_UNLOCKED;
static char pairingCode[8] = {};
static void clearCode() {
  portENTER_CRITICAL(&codeLock); pairingCode[0] = 0; portEXIT_CRITICAL(&codeLock);
}
class Persistence final : public SendspinPersistenceProvider {
  Preferences store;
public:
  bool begin() { return store.begin("sendspin", false); }
  std::optional<std::vector<uint8_t>> load_blob(const std::string &key) override {
    if (!store.isKey(key.c_str())) return std::nullopt;
    size_t length = store.getBytesLength(key.c_str());
    if (!length || length > 2048) return std::nullopt;
    std::vector<uint8_t> bytes(length);
    if (store.getBytes(key.c_str(), bytes.data(), length) != length) return std::nullopt;
    return bytes;
  }
  bool save_blob(const std::string &key, const uint8_t *data, size_t length) override {
    return store.putBytes(key.c_str(), data, length) == length;
  }
};
class Network final : public SendspinNetworkProvider {
  bool is_network_ready() override { return weatherNetworkReady(); }
};
class Visualizer final : public VisualizerRoleListener {
  uint32_t lastPeak = 0;
public:
  void on_loudness(int64_t time, uint16_t value) override {
    lastStreamData.store(millis());
    loudness.store(value); ++levelEvents;
    Event event{uint32_t(time / 1000), EventType::Loudness, false, value};
    xQueueSend(events, &event, 0);
  }
  void on_beat(int64_t time, bool downbeat) override {
    lastStreamData.store(millis());
    ++beatEvents;
    const unsigned level = sensitivity.load();
    const bool heavy = downbeat || level == 9 || loudness.load() >= 56000 - 4000 * level;
    Event event{uint32_t(time / 1000), EventType::Beat, downbeat, uint16_t(heavy)};
    xQueueSend(events, &event, 0);
  }
  void on_peak(int64_t time, uint8_t strength) override {
    lastStreamData.store(millis());
    ++peakEvents;
    // Transients are only a fallback when the server has no musical beat data.
    uint32_t now = uint32_t(time / 1000);
    const unsigned level = sensitivity.load();
    if (!beatSupported.load() && strength >= 24 - 2 * level && uint32_t(now - lastPeak) >= 180) {
      lastPeak = now;
      ++beatEvents;
      Event event{now, EventType::Beat, false, uint16_t(strength >= 32 - 2 * level)};
      xQueueSend(events, &event, 0);
    }
    // High sensitivity can use weak attacks even when they are below the
    // Stars threshold or the server also advertises musical beats.
    if (level >= 7 && strength >= 30 - 3 * level) {
      Event event{now, EventType::Ripple, false, 1};
      xQueueSend(events, &event, 0);
    }
  }
  void on_visualizer_stream_start(const ServerVisualizerStreamObject &stream) override {
    bool beats = false;
    for (auto type : stream.types) if (type == VisualizerDataType::BEAT) beats = true;
    beatSupported.store(beats);
    lastStreamData.store(millis());
    streaming.store(!stream.types.empty());
    Serial.printf("Sendspin stream started, musical_beats=%u free_heap=%u\n", beats, ESP.getFreeHeap());
  }
  void on_visualizer_stream_end() override { streaming.store(false); clear(); }
  void on_visualizer_stream_clear() override { clear(); }
  void clear() {
    loudness.store(0);
    Event event{0, EventType::Clear, false}; xQueueSend(events, &event, 0);
  }
};
class Listener final : public SendspinClientListener {
public:
  void on_pairing_code(std::string_view code, SendspinPairingCodeFormat format) override {
    if (format != SendspinPairingCodeFormat::DIGITS || code.size() != 6) return;
    portENTER_CRITICAL(&codeLock);
    memcpy(pairingCode, code.data(), 3);
    pairingCode[3] = '-';
    memcpy(pairingCode + 4, code.data() + 3, 3);
    pairingCode[7] = 0;
    portEXIT_CRITICAL(&codeLock);
    Serial.printf("Sendspin pairing code: %.*s-%.*s (separate from Matter)\n", 3, code.data(), 3, code.data()+3);
  }
  void on_clear_pairing_code() override { clearCode(); }
  void on_paired(std::string_view) override {
    Serial.printf("Sendspin paired; free_heap=%u largest_block=%u\n", ESP.getFreeHeap(),
                  heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  }
  void on_request_high_performance() override { esp_wifi_set_ps(WIFI_PS_NONE); }
};
void worker(void *) {
  Persistence persistence;
  Network network;
  Visualizer visualization;
  Listener listener;
  if (!persistence.begin()) { failed.store(true); vTaskDelete(nullptr); return; }
  std::unique_ptr<SendspinClient> client;
  uint32_t lastAttempt = 0;
  bool advertised = false;
  while (true) {
    bool enable = wanted.load() && weatherNetworkReady();
    if (enable && !client && !weatherBusy() && (!lastAttempt || uint32_t(millis() - lastAttempt) >= 30000)) {
      lastAttempt = millis();
      constexpr auto internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
      const size_t free = heap_caps_get_free_size(internal);
      const size_t largest = heap_caps_get_largest_free_block(internal);
#if CONFIG_IDF_TARGET_ESP32C5
      const bool externalBuffers = psramFound() &&
          heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) >= 40000;
#else
      constexpr bool externalBuffers = false;
#endif
      // C5 puts the ring and Noise buffers in PSRAM. Its contiguous SRAM
      // requirement is for task stacks and control data, not the ring.
      if (free < (externalBuffers ? 42000 : 80000) ||
          largest < (externalBuffers ? 10000 : 40000)) {
        Serial.printf("Sendspin deferred: free_internal=%u largest_internal=%u psram_buffers=%u\n",
                      unsigned(free), unsigned(largest), externalBuffers);
        failed.store(true);
      } else {
        busy.store(true); failed.store(false);
        SendspinClientConfig config;
        config.name = LAMP_PRODUCT_NAME;
        config.product_name = LAMP_PRODUCT_NAME;
        config.manufacturer = LAMP_VENDOR_NAME;
        config.software_version = "1.2.0";
        config.server_port = 8928;
        config.server_max_connections = 1;
        config.max_pairing_records = 5;
        config.pairing_code_out_channels = {SendspinPairingCodeChannel::DISPLAY};
        config.pairing_code_formats = {SendspinPairingCodeFormat::DIGITS};
#if CONFIG_IDF_TARGET_ESP32C5
        config.inbound_ring_location = MemoryLocation::PREFER_EXTERNAL;
        config.noise_buffer_location = MemoryLocation::PREFER_EXTERNAL;
#else
        config.inbound_ring_location = MemoryLocation::PREFER_INTERNAL;
        config.noise_buffer_location = MemoryLocation::PREFER_INTERNAL;
#endif
        client = std::make_unique<SendspinClient>(std::move(config));
        client->set_persistence_provider(&persistence);
        client->set_network_provider(&network);
        client->set_listener(&listener);
        VisualizerRoleConfig visual;
        visual.support.buffer_capacity = 3072;
        visual.stream.types = {VisualizerDataType::LOUDNESS, VisualizerDataType::BEAT, VisualizerDataType::PEAK};
        visual.stream.rate_max = 20;
        client->add_visualizer(std::move(visual)).set_listener(&visualization);
        if (!client->start()) {
          Serial.println("Sendspin startup failed; existing Matter state retained");
          client.reset(); busy.store(false); failed.store(true);
        } else {
          mdns_txt_item_t text[] = {{"path", "/sendspin"}, {"name", LAMP_PRODUCT_NAME}};
          advertised = mdns_service_add(LAMP_PRODUCT_NAME, "_sendspin", "_tcp", 8928, text, 2) == ESP_OK;
          Serial.printf("Native Sendspin listening on 8928; discovery=%u free_heap=%u largest_block=%u\n",
                        advertised, ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
        }
      }
    }
    if (client) {
      if (!enable) {
        if (advertised) mdns_service_remove("_sendspin", "_tcp");
        advertised = false;
        client->stop(); client.reset();
        streaming.store(false); busy.store(false); clearCode();
        visualization.clear(); lastAttempt = 0;
        Serial.printf("Sendspin stopped; free_heap=%u\n", ESP.getFreeHeap());
      } else client->loop();
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
} // namespace
bool sendspinStarsBegin() {
  events = xQueueCreate(24, sizeof(Event));
  sky = lamp::Starfield(esp_random());
  return events && xTaskCreate(worker, "stars-owner", 6144, nullptr, 1, nullptr) == pdPASS;
}
bool sendspinSetSensitivity(uint8_t level) {
  if (level >= SENDSPIN_SENSITIVITY_LEVELS) return false;
  sensitivity.store(level);
  return true;
}
void sendspinStarsEnable(bool enabled) { wanted.store(enabled); }
bool sendspinStarsBusy() { return busy.load(); }
void sendspinStarsDiagnostics() {
  if (busy.load()) Serial.printf("Sendspin: streaming=%u loudness=%u level_events=%u beats=%u peaks=%u\n",
      streaming.load(), loudness.load(), unsigned(levelEvents.load()),
      unsigned(beatEvents.load()), unsigned(peakEvents.load()));
}
bool sendspinStarsPairingCode(char (&out)[8]) {
  portENTER_CRITICAL(&codeLock); memcpy(out, pairingCode, 8); portEXIT_CRITICAL(&codeLock);
  return out[0] != 0;
}
void sendspinStarsPoll() {
  sky.setLoudness(loudness.load());
  Event event;
  while (xQueueReceive(events, &event, 0) == pdTRUE) {
    if (event.type == EventType::Clear) {
      sky.clear();
      rippleCount = 0;
      rippleLoudnessBaseline = 0;
      continue;
    }

    bool launch = event.level != 0;
    if (event.type == EventType::Loudness) {
      sky.sample(event.timestamp, event.level);
      const unsigned level = sensitivity.load();
      const unsigned gap = level == 9 ? 550 : 700;
      const bool quietGap = !rippleCount ||
          int32_t(event.timestamp - rippleStarts[rippleCount - 1]) >= int32_t(gap);
      const bool rising = int(event.level) - int(rippleLoudnessBaseline) >= 7200 - 700 * int(level);
      launch = level >= 7 && event.level >= 1024 && (rising || quietGap);
      rippleLoudnessBaseline = (unsigned(rippleLoudnessBaseline) * 7 + event.level) / 8;
    } else if (event.type == EventType::Beat) {
      sky.beat(event.timestamp, event.downbeat);
    }

    const uint32_t now = millis();
    // Preserve the time that Sendspin mapped onto the device clock.
    const int32_t age = int32_t(now - event.timestamp);
    if (launch && age <= 200)
      startRipple(age < 0 ? now : event.timestamp);
  }
}
bool sendspinStarsPlaying() {
  return streaming.load() && uint32_t(millis() - lastStreamData.load()) < 3000;
}

static void drawCircles(lamp::Frame &frame, uint32_t now) {
  retireRipples(now);
  int innerSquared[rippleCapacity], outerSquared[rippleCapacity];
  uint8_t levels[rippleCapacity];
  for (unsigned i = 0; i < rippleCount; ++i) {
    // Begin with the center four pixels and move past the far corners.
    const uint32_t age = now - rippleStarts[i];
    const int radius = 16 + int(age * 222 / rippleLifetimeMs);
    const int inner = std::max(0, radius - 30);
    innerSquared[i] = inner * inner;
    outerSquared[i] = radius * radius;
    levels[i] = uint8_t((rippleLifetimeMs - age) * 255 / rippleLifetimeMs);
  }
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      // Match the actual 36:52 panel proportions.
      const int dx = (2 * x - 15) * 9;
      const int dy = (2 * y - 15) * 13;
      const int distanceSquared = dx * dx + dy * dy;
      uint8_t brightness = 0;
      for (unsigned i = 0; i < rippleCount; ++i) {
        if (distanceSquared >= innerSquared[i] && distanceSquared <= outerSquared[i])
          brightness = std::max(brightness, levels[i]);
      }
      if (brightness) frame.dot(x, y, brightness);
    }
  }
}

void sendspinStarsDraw(lamp::Frame &frame, uint32_t now, bool circles) {
  if (sendspinStarsPlaying()) {
    if (circles) drawCircles(frame, millis());
    else sky.draw(frame, now);
  } else if (failed.load()) {
    lamp::text(frame, "ERR", 1, 5);
  } else {
    // Monochrome raster of the official Sendspin logomark, compensated for
    // the portrait panel's taller pixels.
    constexpr uint16_t logo[] = {
        0x03f4, 0x07f6, 0x05ca, 0x070a, 0x2566,
        0x66a4, 0x50f0, 0x53a0, 0x6fe0, 0x2fc0,
    };
    for (unsigned y = 0; y < sizeof(logo) / sizeof(logo[0]); ++y)
      for (unsigned x = 0; x < 16; ++x)
        if (logo[y] & (1u << (15 - x))) frame.dot(x, y + 3);
  }
}
