#include <Arduino.h>
#include "firmware_update.h"

#if CONFIG_IDF_TARGET_ESP32C5
#include <Preferences.h>
#include <WebServer.h>
#include <atomic>
#include <cstring>
#include <esp_app_desc.h>
#include <esp_crt_bundle.h>
#include <esp_https_ota.h>
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include "config.h"
#include "sendspin_stars.h"
#include "weather.h"

namespace {
constexpr uint16_t updatePort = 8080;
enum class Job { Idle, Check, Install };
std::atomic<Job> job{Job::Idle};
std::atomic<bool> accessReady{false};
char password[33]{}, csrf[33]{};
esp_app_desc_t candidate{};
bool checked = false;
const char *status = "Check for the latest C5 firmware.";

void hex(char *out, const uint8_t *bytes, size_t length) {
  constexpr char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < length; ++i) {
    out[2 * i] = digits[bytes[i] >> 4];
    out[2 * i + 1] = digits[bytes[i] & 15];
  }
  out[2 * length] = 0;
}

void makeSecret(char (&out)[33]) {
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  hex(out, bytes, sizeof(bytes));
}

IPAddress stationAddress() {
  auto *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t ip{};
  if (!netif || !esp_netif_is_netif_up(netif) || esp_netif_get_ip_info(netif, &ip) != ESP_OK)
    return IPAddress();
  return IPAddress(ip.ip.addr);
}

bool sameImage(const esp_app_desc_t &first, const esp_app_desc_t &second) {
  return memcmp(first.app_elf_sha256, second.app_elf_sha256, sizeof(first.app_elf_sha256)) == 0;
}

bool authorized(WebServer &server) {
  if (server.authenticate("lamp", password)) return true;
  server.requestAuthentication(DIGEST_AUTH, "OBEGRANSAD firmware update");
  return false;
}

void servePage(WebServer &server) {
  if (!authorized(server)) return;
  const auto current = job.load();
  char runningId[17], latestId[17];
  hex(runningId, esp_app_get_description()->app_elf_sha256, 8);
  hex(latestId, candidate.app_elf_sha256, 8);
  String html;
  html.reserve(1500);
  html = "<!doctype html><html lang=en><meta charset=utf-8>"
         "<meta name=viewport content='width=device-width,initial-scale=1'>"
         "<title>OBEGRANSAD firmware update</title>"
         "<style>body{font:1rem system-ui;margin:3rem auto;padding:0 1rem;max-width:34rem}"
         "button{font:inherit;padding:.65rem 1rem;margin:.4rem 0}code{font-size:1em}</style>";
  if (current != Job::Idle) html += "<meta http-equiv=refresh content=3>";
  html += "<h1>OBEGRANSAD firmware update</h1><p>Seeed Studio XIAO ESP32-C5</p><p>Running build <code>";
  html += runningId;
  html += "</code></p>";
  if (checked) {
    html += "<p>Latest checked build <code>";
    html += latestId;
    html += "</code></p>";
  }
  html += "<p>";
  html += status;
  html += "</p>";
  if (current == Job::Idle) {
    auto form = [&](const char *action, const char *label) {
      html += "<form method=post action='";
      html += action;
      html += "'><input type=hidden name=token value='";
      html += csrf;
      html += "'><button>";
      html += label;
      html += "</button></form>";
    };
    form("/check", "Check for update");
    if (checked && !sameImage(candidate, *esp_app_get_description()))
      form("/install", "Install update");
  }
  html += "</html>";
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("X-Frame-Options", "DENY");
  server.send(200, "text/html; charset=utf-8", html);
}

void requestJob(WebServer &server, Job requested) {
  if (!authorized(server)) return;
  if (!server.hasArg("token") || server.arg("token") != csrf) {
    server.send(403, "text/plain", "Invalid update request");
    return;
  }
  if (requested == Job::Install &&
      (!checked || sameImage(candidate, *esp_app_get_description()))) {
    server.send(409, "text/plain", "Check for an available update first");
    return;
  }
  if (job.load() != Job::Idle) {
    server.send(409, "text/plain", "An update operation is already running");
    return;
  }
  if (time(nullptr) < 1704067200) {
    status = "The lamp is still waiting for time synchronization. Try again once the clock is set.";
  } else {
    status = requested == Job::Check ? "Checking GitHub for the latest build..." : "Downloading and verifying the update...";
    job.store(requested);
  }
  server.sendHeader("Location", "/");
  server.send(303);
}

esp_err_t fetchImage(Job requested) {
  esp_http_client_config_t http{};
  http.url = C5_OTA_URL;
  http.crt_bundle_attach = esp_crt_bundle_attach;
  http.timeout_ms = 15000;
  http.disable_auto_redirect = true;
  esp_https_ota_config_t config{};
  config.http_config = &http;
  esp_https_ota_handle_t handle = nullptr;
  auto error = esp_https_ota_begin(&config, &handle);
  if (error != ESP_OK) return error;

  esp_app_desc_t incoming{};
  error = esp_https_ota_get_img_desc(handle, &incoming);
  const auto *running = esp_app_get_description();
  if (error == ESP_OK &&
      memcmp(incoming.project_name, running->project_name, sizeof(incoming.project_name)) != 0)
    error = ESP_ERR_INVALID_ARG;
  if (requested == Job::Check) {
    esp_https_ota_abort(handle);
    if (error == ESP_OK) {
      candidate = incoming;
      checked = true;
      status = sameImage(candidate, *running) ? "You’re up to date." : "An update is ready to install.";
    }
    return error;
  }

  if (error == ESP_OK && !sameImage(candidate, incoming)) {
    checked = false;
    esp_https_ota_abort(handle);
    return ESP_ERR_INVALID_STATE;
  }
  if (error == ESP_OK) {
    const uint32_t started = millis();
    do {
      error = esp_https_ota_perform(handle);
      if (uint32_t(millis() - started) > 180000) {
        error = ESP_ERR_TIMEOUT;
        break;
      }
      if (error == ESP_ERR_HTTPS_OTA_IN_PROGRESS) vTaskDelay(1);
    } while (error == ESP_ERR_HTTPS_OTA_IN_PROGRESS);
    if (error == ESP_OK && !esp_https_ota_is_complete_data_received(handle))
      error = ESP_FAIL;
  }
  if (error == ESP_OK) return esp_https_ota_finish(handle);
  esp_https_ota_abort(handle);
  return error;
}

void runJob(Job requested) {
  // Give the display loop time to see the request and stop competing TLS work.
  vTaskDelay(pdMS_TO_TICKS(100));
  const uint32_t waitStarted = millis();
  while ((sendspinStarsBusy() || weatherBusy()) && uint32_t(millis() - waitStarted) < 20000)
    vTaskDelay(pdMS_TO_TICKS(25));
  if (requested == Job::Check) checked = false;
  const auto error = (sendspinStarsBusy() || weatherBusy()) ? ESP_ERR_TIMEOUT : fetchImage(requested);
  if (error != ESP_OK) {
    status = requested == Job::Check ? "Couldn’t check for an update. Try again."
                                    : "Update not installed. Check again and retry.";
    Serial.printf("C5 OTA failed: %s\n", esp_err_to_name(error));
  } else if (requested == Job::Install) {
    Serial.println("C5 OTA verified. Restarting.");
    ESP.restart();
  }
  job.store(Job::Idle);
}

void worker(void *) {
  while (!weatherNetworkReady()) vTaskDelay(pdMS_TO_TICKS(100));
  Preferences prefs;
  if (!prefs.begin("c5-ota", false)) {
    Serial.println("Could not open OTA credential storage");
    vTaskDelete(nullptr);
    return;
  }
  const String stored = prefs.getString("password", "");
  if (stored.length() == 32) {
    memcpy(password, stored.c_str(), sizeof(password));
  } else {
    makeSecret(password);
    if (prefs.putString("password", password) != 32) {
      Serial.println("Could not save OTA password");
      vTaskDelete(nullptr);
      return;
    }
  }
  prefs.end();
  makeSecret(csrf);
  accessReady.store(true);

  for (;;) {
    const IPAddress address = stationAddress();
    if (address == IPAddress()) {
      vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }
    WebServer server(address, updatePort);
    server.on("/", HTTP_GET, [&] { servePage(server); });
    server.on("/check", HTTP_POST, [&] { requestJob(server, Job::Check); });
    server.on("/install", HTTP_POST, [&] { requestJob(server, Job::Install); });
    server.begin();
    firmwareUpdatePrintAccess();
    while (stationAddress() == address) {
      server.handleClient();
      const auto requested = job.load();
      if (requested != Job::Idle) runJob(requested);
      vTaskDelay(pdMS_TO_TICKS(15));
    }
  }
}
} // namespace

void firmwareUpdateBegin() {
  if (xTaskCreate(worker, "https-ota", 8192, nullptr, 1, nullptr) != pdPASS)
    Serial.println("Could not start the C5 update service");
}

bool firmwareUpdateBusy() { return job.load() != Job::Idle; }

const char *firmwareUpdateMessage() {
  switch (job.load()) {
    case Job::Check: return "CHECKING UPDATE   ";
    case Job::Install: return "UPDATING   ";
    default: return nullptr;
  }
}

void firmwareUpdatePrintAccess() {
  const auto address = stationAddress();
  if (!accessReady.load() || address == IPAddress()) {
    Serial.println("OTA panel is waiting for Wi-Fi");
    return;
  }
  Serial.printf("C5 update panel: http://%s:%u/  user=lamp  password=%s\n",
                address.toString().c_str(), updatePort, password);
}

void firmwareUpdatePoll() {
  // A new slot is accepted after setup completes and the main loop has
  // survived startup. The bootloader can roll back an unconfirmed image.
  static bool checkedBoot = false;
  if (checkedBoot || millis() < 20000) return;
  checkedBoot = true;
  esp_ota_img_states_t state;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
      state == ESP_OTA_IMG_PENDING_VERIFY) {
    const auto error = esp_ota_mark_app_valid_cancel_rollback();
    if (error != ESP_OK) Serial.printf("OTA confirmation failed: %s\n", esp_err_to_name(error));
  }
}
#else
void firmwareUpdateBegin() {}
bool firmwareUpdateBusy() { return false; }
const char *firmwareUpdateMessage() { return nullptr; }
void firmwareUpdatePrintAccess() {}
void firmwareUpdatePoll() {}
#endif
