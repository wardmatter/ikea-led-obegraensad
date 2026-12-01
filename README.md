# OBEGRÄNSAD Matter clock for XIAO ESP32C6

A minimal firmware fork of [ph1p/ikea-led-obegraensad](https://github.com/ph1p/ikea-led-obegraensad), specifically for the **Seeed Studio XIAO ESP32C6** and the lamp's original 16×16 monochrome LED panel.

- Matter dimmable light: power and global brightness.
- Standard Matter **Mode Select** server (cluster `0x0050`): Big Clock, Small Clock, Weather, Moon, Sendspin Stars and Sendspin Circles.
- External button: cycle the six modes and off; hold for ten seconds to reset Matter and show the pairing code after reboot.
- Automatic pairing on an uncommissioned device. No Wi-Fi captive portal, web console, DDP, games, scheduler, filesystem or OTA updater. The Sendspin listener stays available in every display mode once Wi-Fi is ready.
- Original upstream clock digits, weather icons, degree/minus signs and layouts.
- A plain moon compensated for the 36 cm wide × 52 cm tall panel, with a clearly dimmed dark hemisphere.

## Wiring

The firmware uses the XIAO board definition, hardware SPI and USB serial. These are **XIAO header labels and their actual ESP32-C6 GPIOs**, verified against [Seeed's pin map](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/#pin-map).

| Lamp signal | XIAO header | GPIO |
| --- | --- | --- |
| EN, output enable | D0 | 0 |
| IN, serial data | D10 / MOSI | 18 |
| CLK | D8 / SCK | 19 |
| CLA, latch | D3 | 21 |
| External button, one terminal | D1 | 1 |
| External button, other terminal | GND | GND |
| Lamp/controller common ground | GND | GND |

Keep the lamp's 5V power supply. The XIAO requires a suitable power connection; its GPIOs use 3.3V logic. Do not connect a 5V signal directly to a GPIO. The original lamp controller must be disconnected before driving its shift registers; see the [upstream hardware modification instructions](https://github.com/ph1p/ikea-led-obegraensad#the-panels). The lamp's EN signal is not the XIAO's EN/reset pin.

GPIO9/BOOT, GPIO12/13 for USB, GPIO3/14 for antenna control and GPIO15 for the onboard LED are not used for lamp wiring. The board's antenna switch selects the onboard antenna. The external button uses the internal pull-up and connects to ground when pressed. Pins and display rotation are configured in `include/config.h`.

## Build and upload

Install PlatformIO Core with Python 3.12 or later:

```sh
python3 -m venv .venv
. .venv/bin/activate
pip install platformio==6.2.0 pyyaml
pio run -e esp32-c6
pio run -e esp32-c6 -t upload
pio device monitor -b 115200
```

The environment selects `seeed_xiao_esp32c6` and pins pioarduino **55.03.312-1**, Arduino-ESP32 **3.3.12** and ESP-IDF **5.5.5**. The official older PlatformIO Arduino platform does not provide this Matter build. No `secrets.h` is required: the commissioner supplies Wi-Fi credentials over BLE. Endpoint 0 explicitly selects Wi-Fi, omits Thread Network Diagnostics, and exposes the Matter Time Synchronization cluster (0x0038). The commissioner has the first opportunity to set UTC. If UTC is still unavailable 60 seconds after Wi-Fi comes up and commissioning has closed, a one-time SNTP fallback initializes the clock and reports its source through TimeSync. The local display uses the configured POSIX time zone.

The custom 4MB partition table reserves 64KB for NVS, a PHY partition and a single application partition. There is no OTA slot or filesystem. Migrating from the original firmware changes the partition table: back up anything needed from the old device, then use `pio run -e esp32-c6 -t erase` once before the first upload. Erasing an already commissioned device removes its pairing as well.

`tools/flash_layout.py` corrects the pinned platform's upload offset for the factory application at `0x20000` and removes its default OTA initialization image, which would overlap NVS. Keep this upload hook enabled.

If automatic upload cannot enter the bootloader, hold the XIAO's BOOT button while connecting USB, then release it and upload. BOOT is separate from the external mode button.

## Pairing

On first boot, Matter opens its commissioning window and the lamp scrolls `PAIR` followed by the 11-digit manual pairing code. In the controller's add-Matter-device flow, select manual code entry. The USB serial log also prints a URL displaying the corresponding scannable QR code.

**The lamp cannot display a scannable QR code.** A QR symbol requires at least 21×21 modules, plus its quiet zone; this lamp has only 16×16 LEDs. Cropping, scrolling or shrinking a QR code onto it would not work. Displaying the QR on the lamp requires an additional higher-resolution display. The manual pairing code is the on-lamp alternative implemented here.

Hold the external button for **ten seconds** to reset Matter. This clears existing Matter fabrics and network commissioning data and reboots the lamp. On reboot the lamp opens a five-minute commissioning window and scrolls its Matter pairing code. Releasing after a long hold does not also advance the mode. A single press advances the mode after the 300 ms double-press window. The separate Matter Generic Switch endpoint reports single, double, and three-second long presses. Double presses can trigger Matter automations without cycling the local display. Single presses leave the display alone during commissioning. The pairing screen temporarily overrides the saved off/brightness state so it remains readable; the previous state returns when pairing closes or completes.

This pinned Arduino SDK uses its development Matter identity, test attestation certificates and fixed setup credentials. It is a personal development firmware, not a provisioned/certified commercial Matter product. For deployment, provision per-device credentials and attestation using an ESP-Matter build and derive onboarding codes from that provider instead of the SDK's fixed Arduino helper functions.

## Controls and modes

A short button press cycles:

**Big Clock → Small Clock → Weather → Moon → Sendspin Stars → Sendspin Circles → Off → Big Clock**

Matter On/Off resumes the selected mode. A physical button press from off starts Big Clock. Brightness affects the entire panel through active-low output-enable PWM. Mode Select changes the selected mode without forcing the light on. Local button changes report the updated mode and power to Matter. Settings are saved after two seconds without further changes, reducing flash writes while dimming.

| Mode Select value | Label | Display |
| --- | --- | --- |
| 0 | Big Clock | Large HH above MM, 24-hour time |
| 1 | Small Clock | Compact HH above MM, 24-hour time |
| 2 | Weather | Weather icon and temperature in °C |
| 3 | Moon | Lunar phase with a dim dark hemisphere |
| 4 | Sendspin Stars | Beat-triggered stars with loudness-controlled brightness |
| 5 | Sendspin Circles | Expanding rings fade quickly after strong rhythm hits |

Mode labels and values are supplied directly by firmware through `SupportedModes`, with `CurrentMode` and `ChangeToMode`. No custom factory partition is needed. Controller support for showing a Mode Select UI varies; a controller must support cluster `0x0050` to expose the selector. Power and brightness remain available through the standard light clusters.

With `chip-tool`, substitute the commissioned node ID and the actual light endpoint ID:

```sh
chip-tool modeselect read supported-modes NODE ENDPOINT
chip-tool modeselect read current-mode NODE ENDPOINT
chip-tool modeselect change-to-mode 3 NODE ENDPOINT
chip-tool onoff on NODE ENDPOINT
chip-tool levelcontrol move-to-level-with-on-off 128 0 0 0 NODE ENDPOINT
```

### Time and weather configuration

Edit `include/config.h` before building:

- `TIMEZONE`: POSIX time-zone string. Default `CST-8` is China Standard Time. For example, `CET-1CEST,M3.5.0,M10.5.0/3` follows Central European daylight saving.
- `NTP_SERVER` and the two backup hostnames: reachable NTP servers. Synchronization starts after Matter’s Wi-Fi station has an IP address, and retries if time is still unavailable.
- `WEATHER_LOCATION`: empty by default, enabling wttr.in automatic location detection from the lamp’s public IP. Set a city only if you want to override automatic detection. A VPN, mobile carrier or distant ISP egress can affect the detected city.
- `PANEL_WIDTH_CM` / `PANEL_HEIGHT_CM`: default 36 / 52, matching the lamp mounted in portrait orientation. Moon geometry compensates for the unequal horizontal and vertical LED spacing; quarter-turn rotations swap the logical dimensions.
- `DISPLAY_ROTATION`: clockwise quarter turns, 0 through 3.

Clock and lunar phase wait for valid NTP time and show `--` beforehand. After synchronization they continue without internet until power is lost. There is no battery-backed clock. Moon phase uses approximate solar/lunar ecliptic longitudes with the dominant lunar orbital perturbations, rather than a constant synodic month. It is checked against [US Naval Observatory primary-phase times](https://aa.usno.navy.mil/calculated/moon/phases?date=2026-01-01&format=p&nump=60). The rendering uses the northern-hemisphere convention: waxing illuminated on the right, waning on the left.

Clock and weather rendering retain the original bitmap bytes from `src/signs.cpp`, original digit positions, leading-zero handling, weather-code groups, degree/minus signs and icon brightness. The relevant assets are kept as fixed arrays in `include/signs.h`, so the original appearance does not require the former plugin system or web console. The original project itself configured Hamburg; automatic location detection comes from using wttr.in with an empty city.

Weather uses the original [wttr.in](https://github.com/chubin/wttr.in) `?format=j2&lang=en` API and Arduino `HTTPClient` / `ArduinoJson` libraries. HTTPS verifies certificates using the SDK's CA bundle. A background worker streams and filters the response, validates both temperature and condition code, and logs the detected city. Connection readiness is read from the ESP-IDF station interface because Matter owns Wi-Fi; the unstarted Arduino Wi-Fi wrapper cannot report this connection. This avoids the original parser's fixed 2048-byte document limit and keeps network waits out of the button/display loop. It fetches once after the network/time become ready, then refreshes every 30 minutes while Weather is selected, retries failures after one minute, and treats data older than two hours as unavailable. Unavailable data shows `NO WEATHER`. The weather service and NTP need internet; Matter control is local.

The grayscale driver uses 16 brightness levels per pixel, independently of global Matter brightness. This shortens the complete PWM sequence to 500 Hz at an 8 kHz slot rate; the previous 64-level sequence repeated at 125 Hz. A priority-3 GPTimer interrupt in internal RAM transfers precomputed grayscale words to the ESP32-C6 SPI2 peripheral every 125 microseconds. Hardware SPI chip select drives the latch, rising after all 256 bits have shifted. The data clock is 4 MHz with 2-microsecond latch setup/hold intervals; the earlier 10 MHz / short-latch version was suspected of producing random pixels on sparse clock/weather images. There are no FreeRTOS task wakeups, SPI mutexes, logging calls or flash reads in the refresh interrupt. This replaces the previous task-driven 200-microsecond refresh, which showed severe visible flicker on the installed lamp. The global output-enable PWM is 32 kHz, four periods per grayscale slot. Binary frames, including both clocks, are transferred only when their pixels change and then remain latched without repeated data/clock traffic. Grayscale refresh runs only for frames that need intermediate pixel brightness. Unchanged global brightness is not rewritten to LEDC every display loop.

The moon's lit/dark regions now use 16/1 slots: `MOON_DARK_LEVEL=16`, or 6.25% output on the dark side. The prior 50% and 25% versions were both too bright on the physical diffuser and are rejected defaults. The dark-side pulse repeats at a nominal 500 Hz, preserving the previously accepted 6.25% duty. Tune the level in `include/config.h` for the installed diffuser and room. The original weather icon/degree levels of 100/50 out of 255 are quantized to 6/3 of 16 slots when grayscale is enabled. The moon is a continuous disk with no facial features. Geometry uses the supplied overall dimensions as an estimate of LED pitch; the preview shows that physical aspect ratio and approximate gamma-2 perceived brightness.

The USB status includes refresh frame count, SPI busy skips, static-frame holds and maximum observed interrupt spacing. These diagnose timing on the real C6; they cannot prove visual flicker is absent on the installed panel. The installed-lamp check on November 16, 2026 confirmed the 6.25% dark-side contrast is acceptable and flicker is almost gone, with some residual flicker still visible. Keep this contrast as the accepted baseline. The first one-minute timing capture of the earlier 10 MHz hardware-timer version recorded 479,198 transfers, 463 busy skips and a maximum interrupt gap of 343 microseconds; do not describe this version as fully flicker-free.

### Current noise diagnostic

The installed lamp subsequently showed stray lit pixels in blank areas, with clocks cleaner than Weather and Moon. Blank pixels are zero in every PWM plane, so this is not explained by ordinary grayscale shimmer alone. Transfer/latch timing and electrical interference remain suspects, not confirmed root causes.

`DIAGNOSTIC_WEATHER_STATIC=true` temporarily converts the original weather artwork to static 0/255 pixels. This preserves icon/digit shapes while removing continuous weather refresh. It is an isolation test, not the final weather appearance. Restore the flag to false once the test result is recorded. The accepted moon contrast and six-mode controls remain unchanged.

## Verification

```sh
tools/test.sh
pio run -e esp32-c6
```

Native tests with address/undefined-behavior sanitizers cover button bounce, long-hold release, timer wraparound, six-mode/off cycling, reference-frame parity with original clocks and all seven weather icon groups, negative temperatures and degree signs, clock rendering across the day, clipping, grayscale duty and compensated lunar geometry. Upload-layout tests also protect the factory firmware address and NVS region. The ESP32-C6 build separately checks the real SDK and linker. See [display previews](docs/display-preview.png) rendered from the same firmware drawing functions at the physical 36:52 aspect ratio. Regenerate them with `python3 tools/preview.py` (requires Pillow).

Hardware acceptance includes checking panel signal polarity/order, PWM dimming, button interaction, first-boot BLE commissioning, controller Mode Select support, local-state reporting, reboot persistence, live weather access and the moon’s physical appearance on the lamp. Serial startup/status logs verify the connected firmware; the preview cannot replace viewing the installed panel.

The original project's MIT license and attribution remain in `LICENSE`.

## Native Sendspin stars

The lamp advertises “OBEGRANSAD Stars” through `_sendspin._tcp` whenever Wi-Fi is ready and Matter commissioning is closed. Its encrypted Sendspin listener uses port 8928 and `/sendspin`. The Sendspin logo marks standby. After ten minutes without visualizer data, the lamp returns to Small Clock and reports the mode change to Matter. Pairing is separate from Matter: enter the six-digit code scrolled on the lamp (also printed over USB) in Music Assistant when requested. GitHub Actions refreshes Sendspin C++ from upstream `main` before building, applies the XIAO compatibility patches, and records the exact upstream SHA in the artifact. Local builds use the snapshot under `lib/` unless refreshed with `python3 tools/refresh_sendspin.py`. A patch or build failure blocks publication and leaves the last successful firmware online. The other upstream libraries and licenses are under `lib/`; Sendspin requires C++20 and ESP-IDF 5.5.2 or newer. A documented HTTP-server compatibility patch is required for Arduino’s prebuilt IDF 5.5.5.

The display endpoint exposes the Matter Boolean State Configuration cluster
(`0x0080`) with the Sensitivity Level feature. Write `CurrentSensitivityLevel`
from 0 to 9, where 9 is most sensitive. The default is 4, and the setting
persists across reboot. It adjusts which rhythm hits trigger the visualizers. At levels 7–9, Circles also reacts to weaker peaks and fresh loudness samples. Level 9 can start a ripple on sustained audio after 550 ms without a trigger.

Only visualizer data is requested: loudness, beats and peaks at up to 20 Hz. Circles launches a ring from the center on downbeats and louder musical beats, or strong transient peaks if the stream has no beat channel. Rings expand and fade out over 750 ms. The lamp does not receive or decode audio. Each beat creates five times the original burst of unique dots (10–40, or up to 45 on downbeats); faster beats increase density and louder passages increase brightness. Each star fades independently to black over a random 1.8–3.8 seconds. There are at most 240 stars, using under 2 KB for the fixed renderer; a full sky replaces its faintest star first. If the server supplies no musical beat channel, transient peaks provide the fallback. Peak sensitivity is 16/255 with a 180 ms retrigger interval. Fresh non-silent loudness samples also add two dots every 400 ms when no rhythm trigger has arrived for 600 ms, keeping sustained passages visible. A square-root brightness curve lifts quieter dots while preserving louder/brighter behavior. Silence or stalled samples produce no new stars; existing dots fade out.

New playback wakes the panel in Stars. Mode changes during playback leave the Sendspin session connected. Weather fetching is deferred during playback or when available heap is below the TLS headroom guard. Testing on November 17, 2026 with the user’s Music Assistant and HomePod Mini Green confirmed discovery, encrypted PIN pairing, group membership as a screen, and receipt of real visualizer data. Listening with Matter connected measured approximately 53–55 KB free heap; the first live stream measured 52,004 bytes free. Its first capture recorded 494 loudness updates and 31 peak events, with 14 fallback rhythm triggers. The server supplied no musical BEAT channel for that playback, so this verifies transient-driven rhythm rather than analyzed musical beats. USB diagnostics count received loudness, beat and peak events so an actual server stream can be distinguished from discovery alone. For USB bench testing, `s` selects Stars, `w` selects Weather, and `c` returns to Big Clock.

The user confirmed that the initial native Sendspin stars responded to music and the display was stable. The subsequent density/fade revision multiplies each burst by five and retains the same streaming and display-refresh paths.

Sensitivity tuning: the user found the first loudness-fill revision (five dots/200 ms, peak threshold 8/255) too sensitive/dense. The next candidate reduces the fill by 80% to two dots/400 ms and uses a 16/255 peak threshold with 180 ms retriggering. Visual acceptance of this candidate is pending.

## Flash from Chrome

GitHub Actions builds the XIAO ESP32C6 firmware and uploads an
`esp32-c6-firmware` artifact. Successful builds on `main` publish the factory image to GitHub Pages.
The same Launchpad link follows the latest successful deployment. Open
[ESP Launchpad for OBEGRANSAD](https://espressif.github.io/esp-launchpad/?flashConfigURL=https%3A%2F%2Fwardmatter.github.io%2Fikea-led-obegraensad%2Flaunchpad.toml)
in desktop Chrome. Plug in the XIAO with a data USB cable, select **Connect**,
choose its serial port, then pick **OBEGRANSAD** and flash.

The Quick Start image is a **factory install** written at `0x0`. It overwrites
the saved settings, including Matter and Sendspin pairings. To update a board
already running this firmware with the same partition layout, download and
unzip the Actions artifact. In Launchpad's **DIY** tab, flash only
`obegraensad-xiao-esp32c6-app.bin` at `0x20000` and leave **Erase Flash** unused
to preserve settings. A fresh board needs the factory image.

For a different fork or a custom Pages domain, update `firmware_images_url`
in `web-flash/launchpad.toml` and use that site's manifest URL in Launchpad.
