#include <esp_heap_caps.h>
#include <Arduino.h>
#include <atomic>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <esp_netif.h>
#include <cstdlib>
#include "config.h"
#include "weather.h"

static QueueHandle_t requests, readings;
static std::atomic<bool> enabled{true}, fetching{false};
void weatherEnable(bool value) { enabled.store(value); }
bool weatherBusy() { return fetching.load(); }
struct FetchGuard { ~FetchGuard() { fetching.store(false); } };
extern const uint8_t certBundleStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t certBundleEnd[] asm("_binary_x509_crt_bundle_end");

bool weatherNetworkReady() {
  // Matter owns Wi-Fi. Arduino's STAClass is never started, so WiFi.status()
  // stays WL_STOPPED even when Matter has connected successfully.
  auto netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t ip = {};
  return netif && esp_netif_is_netif_up(netif) &&
         esp_netif_get_ip_info(netif, &ip) == ESP_OK && ip.ip.addr != 0;
}

static String encodeLocation(const char *location) {
  String encoded;
  constexpr char hex[] = "0123456789ABCDEF";
  for (const unsigned char *p = reinterpret_cast<const unsigned char *>(location); *p; ++p) {
    if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == ',') encoded += char(*p);
    else { encoded += '%'; encoded += hex[*p >> 4]; encoded += hex[*p & 15]; }
  }
  return encoded;
}
static bool number(JsonVariantConst value, double &out) {
  if (value.isNull()) return false;
  if (value.is<double>()) { out = value.as<double>(); return isfinite(out); }
  if (!value.is<const char *>()) return false;
  const char *start = value.as<const char *>();
  char *end = nullptr;
  out = strtod(start, &end);
  return start != end && *end == '\0' && isfinite(out);
}
struct WeatherCache {
  int64_t utcSeconds;
  int32_t temperature;
  int32_t code;
};

static bool validWeather(int temperature, int code) {
  return temperature >= -99 && temperature <= 99 && code >= 0 && code <= 999;
}

static void restoreWeather(Preferences &cache, time_t now) {
  if (cache.getString("location") != WEATHER_LOCATION) return;
  WeatherCache record{};
  if (!cache.isKey("reading") || cache.getBytesLength("reading") != sizeof(record) ||
      cache.getBytes("reading", &record, sizeof(record)) != sizeof(record) ||
      !validWeather(record.temperature, record.code) ||
      record.utcSeconds < 1704067200 || record.utcSeconds > now ||
      now - record.utcSeconds >= WEATHER_STALE_MS / 1000) return;
  const auto age = uint32_t(now - record.utcSeconds) * 1000;
  WeatherReading value{true, record.temperature, record.code, millis() - age};
  xQueueOverwrite(readings, &value);
  Serial.printf("Weather cache restored: %d C, code %d\n", value.temperature, value.code);
}

static void worker(void *) {
  Preferences cache;
  const bool cacheAvailable = cache.begin("lamp-weather", false);
  bool restored = false;
  uint8_t request;
  while (true) {
    xQueueReceive(requests, &request, portMAX_DELAY);
    fetching.store(true);
    FetchGuard done;
    const time_t now = time(nullptr);
    if (!enabled.load() || now < 1704067200) continue;
    if (cacheAvailable && !restored) {
      restoreWeather(cache, now);
      restored = true;
    }
    if (!weatherNetworkReady()) continue;
    // Report actual SRAM contiguity even on boards with a large PSRAM pool.
    constexpr auto internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const size_t largestInternal = heap_caps_get_largest_free_block(internal);
#if CONFIG_IDF_TARGET_ESP32C5
    const bool externalTls = psramFound() &&
        heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) >= 40000;
#else
    constexpr bool externalTls = false;
#endif
    const size_t freeInternal = heap_caps_get_free_size(internal);
    if (freeInternal < (externalTls ? 24000 : 40000) ||
        largestInternal < (externalTls ? 4096 : 18000)) {
      Serial.printf("Weather deferred: free_internal=%u largest_internal=%u\n",
                    unsigned(freeInternal), unsigned(largestInternal));
      continue;
    }
    NetworkClientSecure client;
    client.setCACertBundle(certBundleStart, certBundleEnd - certBundleStart);
    client.setTimeout(8000);
    client.setHandshakeTimeout(8);
    HTTPClient http;
    // Same service and JSON format as the original WeatherPlugin. Empty city
    // uses wttr.in's public-IP location detection, without a separate API.
    String url = "https://wttr.in/" + encodeLocation(WEATHER_LOCATION) + "?format=j2&lang=en";
    http.useHTTP10(true); // getStream() then contains plain JSON, not chunk framing
    http.setReuse(false);
    http.setConnectTimeout(8000);
    http.setTimeout(8000);
    http.setUserAgent("OBEGRAENSAD-Matter/1.1");
    if (!http.begin(client, url)) continue;
    int status = http.GET();
    if (status != HTTP_CODE_OK) {
      Serial.printf("Weather fetch failed: HTTP %d (%s)\n", status, HTTPClient::errorToString(status).c_str());
      if (status < 0) {
        char message[128]{};
        const int tlsError = client.lastError(message, sizeof(message));
        Serial.printf("Weather transport: TLS=%d (%s), free_heap=%u largest_block=%u\n",
                      tlsError, message, ESP.getFreeHeap(),
                      unsigned(heap_caps_get_largest_free_block(internal)));
      }
      http.end();
      continue;
    }
    // Original API fields, filtered and streamed to avoid allocating the whole
    // response or silently overflowing the old fixed 2048-byte JSON document.
    JsonDocument filter, doc;
    filter["current_condition"][0]["temp_C"] = true;
    filter["current_condition"][0]["weatherCode"] = true;
    filter["nearest_area"][0]["areaName"][0]["value"] = true;
    auto result = deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
    http.end();
    if (result) {
      Serial.printf("Weather JSON failed: %s\n", result.c_str());
      continue;
    }
    double temp, code;
    if (!number(doc["current_condition"][0]["temp_C"], temp) ||
        !number(doc["current_condition"][0]["weatherCode"], code) ||
        temp < -99 || temp > 99 || code < 0 || code > 999 || code != floor(code)) {
      Serial.println("Weather response missing valid temperature/code");
      continue;
    }
    WeatherReading value{true, int(lround(temp)), int(code), millis()};
    xQueueOverwrite(readings, &value);
    if (cacheAvailable) {
      const WeatherCache record{time(nullptr), value.temperature, value.code};
      if (cache.getString("location") != WEATHER_LOCATION) {
        if (cache.isKey("reading")) cache.remove("reading");
        cache.putString("location", WEATHER_LOCATION);
      }
      cache.putBytes("reading", &record, sizeof(record));
    }
    const char *area = doc["nearest_area"][0]["areaName"][0]["value"] | "IP-detected location";
    Serial.printf("Weather ready: %s, %d C, wttr code %d (%s)\n", area, value.temperature, value.code,
                  WEATHER_LOCATION[0] ? "configured city" : "automatic public-IP location");
  }
}
bool weatherBegin() {
  readings = xQueueCreate(1, sizeof(WeatherReading));
  requests = xQueueCreate(1, sizeof(uint8_t));
  return readings && requests && xTaskCreate(worker, "weather", 8192, nullptr, 1, nullptr) == pdPASS;
}
void weatherRequest() {
  uint8_t request = 1;
  xQueueOverwrite(requests, &request);
}
WeatherReading weatherReading() {
  WeatherReading value;
  xQueuePeek(readings, &value, 0);
  if (value.valid && uint32_t(millis() - value.updated) > WEATHER_STALE_MS) value.valid = false;
  return value;
}
