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
constexpr unsigned spectrumColumns = 16;
struct SpectrumFrame { uint16_t levels[spectrumColumns]; };
static QueueHandle_t events, spectrumFrames;
static std::atomic<bool> hasSpectrum{false};
struct Event { uint32_t timestamp; uint8_t type; bool downbeat; uint16_t level = 0; };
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
    Event event{uint32_t(time / 1000), 2, false, value};
    xQueueSend(events, &event, 0);
  }
  void on_beat(int64_t time, bool downbeat) override {
    lastStreamData.store(millis());
    ++beatEvents;
    Event event{uint32_t(time / 1000), 1, downbeat};
    xQueueSend(events, &event, 0);
  }
  void on_spectrum(int64_t, const std::vector<uint16_t> &bins) override {
    if (bins.size() != spectrumColumns) return;
    SpectrumFrame frame{};
    for (unsigned x = 0; x < spectrumColumns; ++x) frame.levels[x] = bins[x];
    xQueueOverwrite(spectrumFrames, &frame);
    hasSpectrum.store(true);
    lastStreamData.store(millis());
  }
  void on_peak(int64_t time, uint8_t strength) override {
    lastStreamData.store(millis());
    ++peakEvents;
    // Transients are only a fallback when the server has no musical beat data.
    uint32_t now = uint32_t(time / 1000);
    if (!beatSupported.load() && strength >= 16 && uint32_t(now - lastPeak) >= 180) {
      lastPeak = now; on_beat(time, false);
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
    hasSpectrum.store(false);
    loudness.store(0);
    Event event{0, 0, false}; xQueueSend(events, &event, 0);
  }
};
class Listener final : public SendspinClientListener {
public:
  void on_pairing_code(std::string_view code, SendspinPairingCodeFormat format) override {
    if (format != SendspinPairingCodeFormat::DIGITS || code.size() != 6) return;
    portENTER_CRITICAL(&codeLock);
    memcpy(pairingCode, code.data(), 6); pairingCode[6] = 0;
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
      const size_t free = ESP.getFreeHeap();
      const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
      if (free < 80000 || largest < 40000) {
        Serial.printf("Sendspin deferred: free_heap=%u largest_block=%u\n", unsigned(free), unsigned(largest));
        failed.store(true);
      } else {
        busy.store(true); failed.store(false);
        SendspinClientConfig config;
        config.name = "OBEGRANSAD Stars";
        config.product_name = "XIAO ESP32C6 16x16 visualizer";
        config.manufacturer = "DIY";
        config.software_version = "1.2.0";
        config.server_port = 8928;
        config.server_max_connections = 1;
        config.max_pairing_records = 5;
        config.pairing_code_out_channels = {SendspinPairingCodeChannel::DISPLAY};
        config.pairing_code_formats = {SendspinPairingCodeFormat::DIGITS};
        config.inbound_ring_location = MemoryLocation::PREFER_INTERNAL;
        config.noise_buffer_location = MemoryLocation::PREFER_INTERNAL;
        client = std::make_unique<SendspinClient>(std::move(config));
        client->set_persistence_provider(&persistence);
        client->set_network_provider(&network);
        client->set_listener(&listener);
        VisualizerRoleConfig visual;
        visual.support.buffer_capacity = 4096;
        visual.stream.types = {VisualizerDataType::LOUDNESS, VisualizerDataType::BEAT, VisualizerDataType::PEAK, VisualizerDataType::SPECTRUM};
        visual.stream.spectrum = VisualizerSpectrumConfig{
            .n_disp_bins = spectrumColumns, .scale = VisualizerSpectrumScale::MEL,
            .f_min = 40, .f_max = 16000};
        visual.stream.rate_max = 20;
        client->add_visualizer(std::move(visual)).set_listener(&visualization);
        if (!client->start()) {
          Serial.println("Sendspin startup failed; existing Matter state retained");
          client.reset(); busy.store(false); failed.store(true);
        } else {
          mdns_txt_item_t text[] = {{"path", "/sendspin"}, {"name", "OBEGRANSAD Stars"}};
          advertised = mdns_service_add("OBEGRANSAD Stars", "_sendspin", "_tcp", 8928, text, 2) == ESP_OK;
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
  spectrumFrames = xQueueCreate(1, sizeof(SpectrumFrame));
  sky = lamp::Starfield(esp_random());
  return events && spectrumFrames && xTaskCreate(worker, "stars-owner", 6144, nullptr, 1, nullptr) == pdPASS;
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
static void updateTerrain(uint32_t now);

void sendspinStarsPoll() {
  updateTerrain(millis());
  sky.setLoudness(loudness.load());
  Event event;
  while (xQueueReceive(events, &event, 0) == pdTRUE) {
    if (event.type == 0) sky.clear();
    else if (event.type == 2) sky.sample(event.timestamp, event.level);
    else sky.beat(event.timestamp, event.downbeat);
  }
}
bool sendspinStarsPlaying() {
  return streaming.load() && uint32_t(millis() - lastStreamData.load()) < 3000;
}

static uint8_t terrain[5][8] = {};
static uint32_t terrainUpdated = 0;
static unsigned terrainRows = 0;

static void updateTerrain(uint32_t now) {
  if (!sendspinStarsPlaying()) {
    terrainRows = 0;
    return;
  }
  if (terrainRows && uint32_t(now - terrainUpdated) < 100) return;
  terrainUpdated = now;
  SpectrumFrame spectrum{};
  const bool frequencyData = hasSpectrum.load() && xQueuePeek(spectrumFrames, &spectrum, 0) == pdTRUE;
  memmove(terrain[1], terrain[0], sizeof(terrain) - sizeof(terrain[0]));
  const unsigned level = loudness.load();
  for (unsigned band = 0; band < 8; ++band) {
    const unsigned amplitude = frequencyData
        ? (unsigned(spectrum.levels[2 * band]) + spectrum.levels[2 * band + 1]) / 2
        : level;
    terrain[0][band] = (amplitude * 7 + 32767) / 65535;
  }
  if (terrainRows < 5) ++terrainRows;
}

static void drawTerrain(lamp::Frame &frame) {
  // View a square ground plane from above one corner. Both grid axes
  // retreat from the camera, and perspective compresses the far corner.
  for (int distance = 15; distance >= 0; --distance) {
    for (unsigned row = 0; row < terrainRows; ++row) {
      for (unsigned band = 0; band < 8; ++band) {
        const int frequency = 7 - int(band);
        const int history = 2 * int(row);
        const int depth = frequency + history;
        if (depth != distance) continue;
        const float perspective = 18.0f / (18.0f + depth);
        const float lift = terrain[row][band] * 1.15f;
        const int x = lroundf(7.5f + (frequency - history) * 1.30f * perspective);
        const int y = lroundf(15.0f - (depth * 0.87f + lift) * perspective);
        frame.dot(x, y, uint8_t(244 - depth * 9));
      }
    }
  }
}

void sendspinStarsDraw(lamp::Frame &frame, uint32_t now, bool terrainMode) {
  if (sendspinStarsPlaying()) {
    if (terrainMode) drawTerrain(frame);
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
