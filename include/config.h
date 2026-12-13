#pragma once
#include <cstdint>

inline constexpr char LAMP_VENDOR_NAME[] = "IKEA";
inline constexpr char LAMP_PRODUCT_NAME[] = "OBEGRANSAD Smart Display";

// Use the board-specific header labels in the README.
#if defined(CONFIG_IDF_TARGET_ESP32C5)
constexpr int PIN_ENABLE = 1;  // D0, active-low output enable
constexpr int PIN_DATA = 10;   // D10 / MOSI
constexpr int PIN_CLOCK = 8;   // D8 / SCK
constexpr int PIN_LATCH = 23;  // D4, avoids the D3/GPIO7 boot strap
constexpr int PIN_BUTTON = 0;  // D1, button to GND
constexpr char C5_OTA_URL[] =
    "https://wardmatter.github.io/ikea-led-obegraensad/obegraensad-xiao-esp32c5-app.bin";
#else
// Seeed Studio XIAO ESP32C6: raw GPIO numbers, with board silk labels below.
// External button to GND. Keep USB, BOOT, antenna switch and onboard LED free.
constexpr int PIN_ENABLE = 0;  // D0, active-low output enable
constexpr int PIN_DATA = 18;   // D10 / MOSI
constexpr int PIN_CLOCK = 19;  // D8 / SCK
constexpr int PIN_LATCH = 21;  // D3
constexpr int PIN_BUTTON = 1;  // D1
#endif
constexpr unsigned DISPLAY_ROTATION = 0;  // clockwise quarter turns: 0..3

// POSIX TZ syntax. Default: China Standard Time, no daylight saving.
constexpr const char *TIMEZONE = "CST-8";
constexpr const char *NTP_SERVER = "pool.ntp.org";
constexpr const char *NTP_BACKUP_SERVER = "ntp.aliyun.com";
constexpr const char *NTP_SECOND_BACKUP_SERVER = "time.cloudflare.com";
// Empty city restores wttr.in automatic location detection by public IP.
// A VPN or ISP egress in another city can affect that location.
constexpr const char *WEATHER_LOCATION = "";
constexpr double PANEL_WIDTH_CM = 36;
constexpr double PANEL_HEIGHT_CM = 52;
// Previous 50% and 25% output levels were too bright on the actual diffuser.
// Use 1/16 slots (6.25% output), evenly spaced at 500 Hz by the hardware ISR.
constexpr uint8_t MOON_DARK_LEVEL = 16;
// Temporary noise isolation: preserve weather shapes, but latch all nonzero
// weather pixels at full brightness instead of continuously refreshing them.
constexpr bool DIAGNOSTIC_WEATHER_STATIC = false;
constexpr uint32_t WEATHER_INTERVAL_MS = 30 * 60 * 1000;
constexpr uint32_t WEATHER_STALE_MS = 2 * 60 * 60 * 1000;
