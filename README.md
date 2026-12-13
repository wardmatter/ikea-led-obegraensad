# IKEA OBEGRÄNSAD with Matter and Sendspin

This demo brings **Matter and Sendspin together on Espressif ESP32-C6 and ESP32-C5**. A Seeed Studio XIAO drives the original 16 × 16 LED panel in the IKEA OBEGRÄNSAD lamp. Matter handles power, brightness and display mode. Sendspin turns the music playing in Music Assistant into stars or expanding ripples.

The lamp also works as a clock, weather display and moon phase display. The music still plays through your speakers. The lamp receives the timing and visualizer data it needs to animate the LEDs.

## What you’ll need

- An IKEA OBEGRÄNSAD LED wall lamp and its original 5 V supply
- A Seeed Studio XIAO ESP32-C6 or ESP32-C5, a momentary push button and wiring
- A USB data cable and desktop Chrome
- A Matter controller and Wi-Fi for setup
- Music Assistant with its Sendspin provider enabled if you want music visuals

This is a DIY demo with development Matter credentials. Controller support for Mode Select, button events and sensitivity settings varies.

## 1. Connect the XIAO to the lamp

Disconnect power and detach the original controller before connecting the XIAO to the panel. Keep the original 5 V supply for the lamp and share ground with the XIAO. The XIAO’s GPIO pins use 3.3 V logic. Keep the panel’s 5 V supply wire separate from the GPIO pins. See the [original lamp modification guide](https://ph1p.github.io/ikea-led-obegraensad/getting-started/hardware/) for panel photos.

Moving from a C6 to a C5? **Move only the panel latch from D3 to D4.** Leave the other wires on the same labeled headers. The C5 firmware drives the latch on D4 to avoid using D3, which is a boot-strapping pin on that board.

| Lamp or button connection | [XIAO ESP32-C6 pin map](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/#pin-map) | [XIAO ESP32-C5 pin map](https://wiki.seeedstudio.com/xiao_esp32c5_getting_started/#pin-map) |
| --- | --- | --- |
| Panel data input (DI / IN) | D10 / GPIO18 | D10 / GPIO10 |
| Panel clock (CLK) | D8 / GPIO19 | D8 / GPIO8 |
| Panel latch (CLA) | D3 / GPIO21 | D4 / GPIO23 |
| Panel output enable (EN) | D0 / GPIO0 | D0 / GPIO1 |
| Panel ground | GND | GND |
| Original button, upper terminal | D1 / GPIO1 | D1 / GPIO0 |
| Original button, lower terminal | Already grounded | Already grounded |

**Original button:** Stand the lamp upright in its normal display position. Connect the **upper button terminal to D1** with one wire. The lower terminal already connects to panel ground through the [original PCB traces](https://github.com/ph1p/ikea-led-obegraensad/issues/79). Keep the panel GND connected to XIAO GND. If you use a separate two-pin switch, wire it between D1 and GND.

To check the orientation, disconnect power and release the button. The D1 terminal should be open to panel GND until you press the button. Wiring D1 to the grounded terminal makes the firmware detect a continuous press and can reset Matter after 10 seconds.

The panel’s **EN** goes to **D0**. The XIAO’s own **EN/reset** pin has a different purpose. Use the external button on D1 for mode changes and leave the board’s **BOOT** button available for USB flashing.

## 2. Flash the firmware in Chrome

1. Plug the XIAO into your computer with a USB data cable.
2. In desktop Chrome, open [ESP Launchpad for OBEGRANSAD](https://espressif.github.io/esp-launchpad/?flashConfigURL=https%3A%2F%2Fwardmatter.github.io%2Fikea-led-obegraensad%2Flaunchpad.toml).
3. Click **Connect**, choose the XIAO’s serial port, then select **OBEGRANSAD** and flash. If the board won’t connect, hold its **BOOT** button while plugging it in, then release and try again.

Quick Start installs the latest successful GitHub build for the detected chip and clears saved settings and pairings. Use it for the first install. C5 and C6 firmware are separate.

- **Updating a C6:** Download the [C6 app-only binary](https://wardmatter.github.io/ikea-led-obegraensad/obegraensad-xiao-esp32c6-app.bin), use Launchpad’s **DIY** tab, and write it at `0x20000` with erase disabled. This preserves pairings on a board using this project’s C6 partition layout.

## 3. Add the lamp to Matter

On first boot, the display scrolls **PAIR** and an 11-digit setup code in the form `1234-567-8901`. In your Matter controller, choose **Add device** and enter the code manually. The USB serial monitor at 115200 baud also prints the code and a QR link.

Once paired, try on/off and brightness. Use **Mode Select** if your controller exposes it. Hold the external button for **10 seconds** when you want to reset Matter. The lamp clears its Matter pairing and Wi-Fi setup, reboots and scrolls the setup code again.

### Update a C5 over Wi-Fi

Once the C5 is paired and on Wi-Fi, find its IP address in your router’s client list. The optional USB console command `u` also prints the update address at 115200 baud.

1. Open `http://<lamp-ip>:8080/` from a browser on the same network. Select **Request access**, then press the lamp’s external button once when it scrolls **PRESS TO ALLOW UPDATE**. You have one minute to approve. The approved browser gets ten minutes of access.
2. Choose **Check for update**. The lamp checks the C5 firmware published by this repository’s latest successful GitHub build.
3. If it finds a different build, choose **Install update**. The lamp downloads it over HTTPS, verifies it, and restarts into the other app slot. Pairings and settings are stored separately. Sendspin pauses during the check and install.

If your lamp still opens a username and password dialog, it is running the previous updater. That firmware needs its existing update key to install the new build over Wi-Fi. The button approval becomes available after installing this build.

The browser panel is for your local network. Keep it off the public internet. The first install needs USB, and subsequent updates use Wi-Fi. The C5 uses its 8 MB flash for two app slots and its separate 8 MB PSRAM for working memory. The C6 still uses USB updates. The C5 firmware occupies about **2.69 MiB of each 3.875 MiB OTA slot**. A live Circles test with Matter and Wi-Fi running left about **25 KiB of internal RAM** free. Sendspin buffers and HTTPS allocations use PSRAM to leave room in internal RAM.

## 4. Play music with Sendspin

1. In Music Assistant, find **OBEGRANSAD Smart Display** in the player settings and start setup.
2. Enter the separate six-digit Sendspin code shown on the lamp, in the form `123-456`.
3. Start music on your speaker. Open its **Group members** and add **OBEGRANSAD Smart Display** under **Screens**.

Use the separate Matter Mode Select **Sendspin visualizer** to choose **Stars** (default) or **Circles**. The lamp saves this choice across restarts and wakes in that mode when a new playback session starts. To switch visuals during playback, use **Display mode**. This leaves the saved default unchanged. Sendspin stays available when you change display modes. If you open a Matter sharing window to add a second controller, Sendspin temporarily goes offline and returns when that window closes. Opening the window keeps the saved Sendspin pairing. After 10 minutes without visualizer data, either visualizer returns to Small Clock.

If your controller exposes **Boolean State Configuration**, change **Current Sensitivity Level** to tune the visuals while music plays. The range is **0–9**, with **4** as the default and **9** the most sensitive. If the controls aren’t shown in your app, a Matter client with cluster access can write `CurrentSensitivityLevel` on the display endpoint (cluster `0x0080`).

## Use the lamp day to day

A single press cycles **Big Clock → Small Clock → Weather → Moon → Sendspin Stars → Sendspin Circles → Off**. Press again from off to return to Big Clock. The button also reports single, double and three-second long presses through a separate Matter Generic Switch endpoint for automations.

Weather uses wttr.in to infer the city from the lamp’s public IP. It keeps the last reading for up to two hours, including across reboots once the clock is set, and fetches again when you select Weather or Sendspin playback stops. While Weather is selected, it refreshes every 30 minutes and retries failed requests after 15 seconds. If it picks a nearby town or your VPN’s exit city, set `WEATHER_LOCATION` in [include/config.h](include/config.h) and rebuild. The default display time zone is China Standard Time. Change `TIMEZONE` in the same file if you’re elsewhere. The clock tries Matter TimeSync first and falls back to SNTP after 10 seconds on Wi-Fi if the controller hasn’t supplied UTC. After a power loss it shows the last saved time with a dot in the bottom-right corner until fresh UTC arrives. A fresh install shows `SYNC` until it first learns the time.

## Build it yourself

The project uses Arduino-ESP32 on ESP-IDF with PlatformIO. The board, SDK versions and build flags are in [platformio.ini](platformio.ini). Use `-e esp32-c5` for the C5 and `-e esp32-c6` for the C6. Forks that publish C5 updates should set `C5_OTA_URL` in [include/config.h](include/config.h) to their own public HTTPS C5 app binary.

```sh
python3 -m venv .venv
. .venv/bin/activate
pip install platformio==6.2.0 pyyaml
pio run -e esp32-c6
pio run -e esp32-c6 -t upload
```

Run `tools/test.sh` for the native tests. GitHub Actions and local builds use the same patched Sendspin snapshot. Each firmware artifact includes [the upstream revision and patch details](lib/Sendspin/UPSTREAM.md). To update the dependency, check the compatibility patch against upstream `main`, run `python3 tools/refresh_sendspin.py` locally and test both targets before committing the refreshed snapshot.

## Credits and thanks

Special thanks to **Paulus and Marcel** for introducing me to Sendspin earlier this year. That introduction got me thinking about what Sendspin and Matter could do together on a small ESP32 board.

- **ph1p and contributors** for the original OBEGRÄNSAD firmware, panel wiring guide, clock digits and weather artwork. [ikea-led-obegraensad](https://github.com/ph1p/ikea-led-obegraensad)
- **The Sendspin and Music Assistant contributors** for the protocol, embedded client and server that make this demo possible. [Sendspin specification](https://github.com/Sendspin/spec) · [Sendspin C++](https://github.com/Sendspin/sendspin-cpp) · [Music Assistant](https://github.com/music-assistant/server)
- **Espressif and connectedhomeip contributors** for the ESP32 SDK, Matter implementation, WebSocket transport and browser flashing tools. [Arduino-ESP32](https://github.com/espressif/arduino-esp32) · [ESP-IDF](https://github.com/espressif/esp-idf) · [ESP-Matter](https://github.com/espressif/esp-matter) · [connectedhomeip](https://github.com/project-chip/connectedhomeip) · [ESP WebSocket Client](https://github.com/espressif/esp-protocols/tree/master/components/esp_websocket_client) · [ESP Launchpad](https://github.com/espressif/esp-launchpad)
- **The Noise-C, ArduinoJson and wttr.in contributors** for encrypted Sendspin sessions, JSON parsing and weather data. [Noise-C](https://github.com/rweather/noise-c) · [ESPHome Noise-C fork](https://github.com/esphome-libs/noise-c) · [ArduinoJson](https://github.com/bblanchon/ArduinoJson) · [wttr.in](https://github.com/chubin/wttr.in)
- **PlatformIO, pioarduino and Seeed Studio** for the build tools and XIAO board support. [PlatformIO Core](https://github.com/platformio/platformio-core) · [pioarduino](https://github.com/pioarduino/platform-espressif32) · [Seeed XIAO ESP32C6](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/)
- **IKEA** for the lamp and the inspiration for the expanding ripple animation. [OBEGRÄNSAD video](https://www.ikea.com/pvid/1146236_fe002060.mp4?imwidth=1280)

The original project’s MIT attribution is in [LICENSE](LICENSE). Vendored components carry their respective licenses under [lib/](lib/).
