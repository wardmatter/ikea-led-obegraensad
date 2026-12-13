#include "core.h"
#include "panel_stream.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <climits>
#include <fstream>
#include <algorithm>
#include <array>
using namespace lamp;
static void preview(const char *name, const Frame &f) {
  std::ofstream out(std::string("docs/") + name + ".pgm");
  out << "P2\n16 16\n255\n";
  for (auto pixel : f.pixels) out << unsigned(pixel) << ' ';
}
static void originalFrame(const char *name, const Frame &frame) {
  std::ifstream file(std::string("tests/fixtures/") + name + ".bin", std::ios::binary);
  assert(file.good());
  uint8_t expected[256]; file.read(reinterpret_cast<char *>(expected), 256);
  assert(file.gcount() == 256);
  assert(std::memcmp(expected, frame.pixels, 256) == 0);
}
int main(int argc, char **) {
  static_assert(playbackMode(0) == Mode::SendspinStars);
  static_assert(playbackMode(1) == Mode::SendspinCircles);
  static_assert(playbackMode(255) == Mode::SendspinStars);
  State state;
  for (unsigned i = 1; i < MODE_COUNT; ++i) { state.next(); assert(state.on && unsigned(state.mode) == i); }
  state.next(); assert(!state.on);
  state.next(); assert(state.on && state.mode == Mode::BigClock);
  // A controller can turn off any mode; the button wakes at Big Clock.
  state.mode = Mode::Weather; state.on = false; state.next();
  assert(state.on && state.mode == Mode::BigClock);
  Button button;
  assert(button.update(true, 10) == Press::None);
  assert(button.update(false, 20) == Press::None); // contact bounce
  assert(button.update(true, 25) == Press::None);
  assert(button.update(true, 55) == Press::Down);
  button.update(false, 100);
  assert(button.update(false, 130) == Press::ShortRelease);
  assert(button.update(false, 429) == Press::None);
  assert(button.update(false, 430) == Press::Short);

  button.update(true, 500);
  assert(button.update(true, 530) == Press::Down);
  button.update(false, 580);
  assert(button.update(false, 610) == Press::ShortRelease);
  button.update(true, 900);
  assert(button.update(true, 930) == Press::DownAgain);
  button.update(false, 950);
  assert(button.update(false, 980) == Press::ShortRelease);
  assert(button.update(false, 981) == Press::Double);

  button.update(true, 1000);
  assert(button.update(true, 1030) == Press::Down);
  assert(button.update(true, 4029) == Press::None);
  assert(button.update(true, 4030) == Press::Long);
  assert(button.update(true, 6030) == Press::None);
  assert(button.update(true, 11029) == Press::None);
  assert(button.update(true, 11030) == Press::Reset);
  assert(button.update(true, 11031) == Press::None);
  button.update(false, 11100);
  assert(button.update(false, 11130) == Press::LongRelease);
  assert(button.update(false, 11500) == Press::None);

  Button wrap;
  wrap.update(true, UINT32_MAX - 50);
  wrap.update(true, UINT32_MAX - 20);
  assert(wrap.update(true, 3000) == Press::Long);
  // US Naval Observatory phase times (UTC), independent of our algorithm:
  // https://aa.usno.navy.mil/calculated/moon/phases?date=2026-01-01&format=p&nump=60
  assert(std::abs(std::remainder(moonPhase(1768765920) - 0, 1.0)) < .003); // 2026-01-18T19:52 UTC
  assert(std::abs(std::remainder(moonPhase(1769402820) - 0.25, 1.0)) < .003); // 2026-01-26T04:47 UTC
  assert(std::abs(std::remainder(moonPhase(1769983740) - 0.5, 1.0)) < .003); // 2026-02-01T22:09 UTC
  assert(std::abs(std::remainder(moonPhase(1770640980) - 0.75, 1.0)) < .003); // 2026-02-09T12:43 UTC
  assert(std::abs(std::remainder(moonPhase(1794207720) - 0, 1.0)) < .003); // 2026-11-09T07:02 UTC
  assert(std::abs(std::remainder(moonPhase(1794916080) - 0.25, 1.0)) < .003); // 2026-11-17T11:48 UTC
  assert(std::abs(std::remainder(moonPhase(1795531980) - 0.5, 1.0)) < .003); // 2026-11-24T14:53 UTC
  assert(std::abs(std::remainder(moonPhase(1796105280) - 0.75, 1.0)) < .003); // 2026-12-01T06:08 UTC
  assert(moonPhase(0) >= 0 && moonPhase(0) < 1);
  for (int h = 0; h < 24; ++h) for (int m = 0; m < 60; ++m) {
    Frame f; clock(f, h, m, true); assert(!f.needsGrayscale());
    f.clear(); clock(f, h, m, false); assert(!f.needsGrayscale());
  }
  Frame clipped; text(clipped, "HELLO", -100, -100);
  for (auto p : clipped.pixels) assert(p == 0);
  for (int temp : {-99, -12, -1, 0, 9, 23, 99}) {
    Frame f; weather(f, temp, 386);
  }
  // Snapshot parity with the original project, including minus/degree symbols
  // and the original cloud/sun/lightning/rain/snow/fog artwork.
  for (const auto &sample : {std::array<int,3>{12,34,1}, {9,5,1}, {0,0,1}, {12,34,0}, {9,5,0}}) {
    Frame frame; clock(frame, sample[0], sample[1], sample[2]);
    char name[64]; std::snprintf(name, sizeof(name), "clock-%d-%d-%d", sample[0], sample[1], sample[2]);
    if (sample[2] && sample[0] < 10) {
      // The big clock's new leading hour zero matches the minute-tens zero.
      bool lit = false;
      for (int y = 0; y < 7; ++y) for (int x = 0; x < 8; ++x) {
        assert(frame.pixels[y * 16 + x] == frame.pixels[(y + 8) * 16 + x]);
        lit |= frame.pixels[y * 16 + x] != 0;
        frame.dot(x, y, 0); // Compare the remaining pixels with upstream.
      }
      assert(lit);
    }
    originalFrame(name, frame);
  }
  for (const auto &sample : {std::array<int,2>{23,296}, {-12,338}, {9,113}, {0,119}, {-1,143}, {23,116}, {23,386}}) {
    Frame frame; weather(frame, sample[0], sample[1]);
    char name[64]; std::snprintf(name, sizeof(name), "weather-%d-%d", sample[0], sample[1]);
    originalFrame(name, frame);
  }
  // PWM uses every threshold once, retains black/full white and maps pixel levels to a predictable number of PWM slots.
  bool thresholds[GRAY_LEVELS] = {};
  for (unsigned phase = 0; phase < GRAY_LEVELS; ++phase) {
    unsigned threshold = grayThreshold(phase);
    assert(threshold < GRAY_LEVELS && !thresholds[threshold]);
    thresholds[threshold] = true;
  }
  assert(grayDuty(0) == 0 && grayDuty(255) == 16 && grayDuty(128) == 8 && grayDuty(64) == 4 && grayDuty(16) == 1);
  // Exercise the actual hardware stream encoder, not just the UI bitmap:
  // blank LEDs must stay off, full LEDs stay on and PWM duty is conserved.
  Frame icon; weather(icon, 24, 176);
  uint32_t synchronized[GRAY_LEVELS][8], staggered[GRAY_LEVELS][8];
  panel::encode(icon, synchronized, 0, false);
  panel::encode(icon, staggered, 0, true);
  for (unsigned i = 0; i < 256; ++i) {
    unsigned count = 0;
    for (unsigned phase = 0; phase < GRAY_LEVELS; ++phase) {
      const auto *bytes = reinterpret_cast<const uint8_t *>(staggered[phase]);
      bool lit = bytes[i / 8] & (0x80 >> (i % 8));
      if (lit) ++count;
      if (icon.pixels[panel::positions[i]] == 0) assert(!lit);
    }
    assert(count == grayDuty(icon.pixels[panel::positions[i]]));
  }
  auto biggestLoadStep = [](const uint32_t (&encoded)[GRAY_LEVELS][8]) {
    int load[GRAY_LEVELS] = {}, biggest = 0;
    for (unsigned phase = 0; phase < GRAY_LEVELS; ++phase)
      for (auto word : encoded[phase]) load[phase] += __builtin_popcount(word);
    for (unsigned phase = 0; phase < GRAY_LEVELS; ++phase)
      biggest = std::max(biggest, std::abs(load[phase] - load[(phase + 1) % GRAY_LEVELS]));
    return biggest;
  };
  assert(biggestLoadStep(staggered) < biggestLoadStep(synchronized));
  std::printf("Weather grayscale LED-count step: %d synchronized, %d staggered\n",
              biggestLoadStep(synchronized), biggestLoadStep(staggered));
  unsigned dimPulses = 0;
  for (unsigned phase = 0; phase < GRAY_LEVELS; ++phase) {
    bool on = grayDuty(16) > grayThreshold(phase);
    assert(on == (phase % 16 == 0));
    if (on) ++dimPulses;
  }
  assert(dimPulses == 1); // 8 kHz slots / 16 = 500 Hz dark-side pulses
  Frame binary; assert(!binary.needsGrayscale());
  binary.dot(8, 8); assert(!binary.needsGrayscale());
  binary.dot(7, 8, 100); assert(binary.needsGrayscale());
  binary.dot(7, 8, 0); assert(!binary.needsGrayscale());
  Frame newMoon, fullMoon, quarter, waning;
  moon(newMoon, 0); moon(fullMoon, .5); moon(quarter, .25); moon(waning, .75);
  int minX = 16, maxX = -1, minY = 16, maxY = -1, dark = 0, light = 0;
  for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
    unsigned i = y * 16 + x;
    assert(newMoon.pixels[i] == 0 || newMoon.pixels[i] == 16);
    assert(fullMoon.pixels[i] == 0 || fullMoon.pixels[i] == 255);
    assert((newMoon.pixels[i] != 0) == (fullMoon.pixels[i] != 0));
    if (fullMoon.pixels[i]) {
      minX = std::min(minX,x); maxX = std::max(maxX,x);
      minY = std::min(minY,y); maxY = std::max(maxY,y);
    }
    if (quarter.pixels[i] == 16) ++dark;
    if (quarter.pixels[i] == 255) ++light;
    assert(quarter.pixels[i] == waning.pixels[y * 16 + 15 - x]);
  }
  // The lunar disk has no face or holes: each row is one continuous span.
  for (int y = 0; y < 16; ++y) {
    int left = 16, right = -1;
    for (int x = 0; x < 16; ++x) if (fullMoon.pixels[y * 16 + x]) {
      left = std::min(left,x); right = std::max(right,x);
    }
    for (int x = left; x <= right; ++x) assert(fullMoon.pixels[y * 16 + x] == 255);
  }
  assert(dark == light && dark > 0);
  assert(minX + maxX == 15 && minY + maxY == 15);
  const double widthCM = (maxX - minX + 1) * 36.0 / 16;
  const double heightCM = (maxY - minY + 1) * 52.0 / 16;
  assert(std::abs(widthCM / heightCM - 1) < .05);
  assert(maxX - minX > maxY - minY); // compensated ellipse in grid space
  if (argc > 1) {
    Frame f; clock(f, 12, 34, true); preview("big-clock", f);
    f.clear(); clock(f, 12, 34, false); preview("small-clock", f);
    f.clear(); weather(f, 23, 296); preview("weather-rain", f);
    f.clear(); weather(f, -12, 338); preview("weather-snow", f);
    f.clear(); weather(f, 9, 113); preview("weather-sun", f);
    f.clear(); moon(f, 0); preview("moon-new", f);
    f.clear(); moon(f, .125); preview("moon-crescent", f);
    f.clear(); moon(f, .25); preview("moon-quarter", f);
    f.clear(); moon(f, .375); preview("moon-gibbous", f);
    f.clear(); moon(f, .5); preview("moon-full", f);
    f.clear(); moon(f, .75); preview("moon-waning", f);
  }
  puts("Core tests passed");
}
