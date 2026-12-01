#pragma once
#include <cstdint>
#include <cmath>

namespace lamp {
enum class Mode : uint8_t { BigClock, SmallClock, Weather, Moon, SendspinStars };
constexpr unsigned MODE_COUNT = 5;
struct State {
  Mode mode = Mode::BigClock;
  bool on = true;
  uint8_t brightness = 64;
  void next() {
    if (!on) { on = true; mode = Mode::BigClock; }
    else if (mode == Mode::SendspinStars) on = false;
    else mode = static_cast<Mode>(static_cast<unsigned>(mode) + 1);
  }
};
enum class Press { None, Short, Long };
class Button {
  bool raw_ = false, down_ = false, held_ = false;
  uint32_t changed_ = 0, pressed_ = 0;
public:
  Press update(bool raw, uint32_t now) {
    if (raw != raw_) { raw_ = raw; changed_ = now; }
    if (raw_ != down_ && uint32_t(now - changed_) >= 30) {
      down_ = raw_;
      if (down_) { pressed_ = now; held_ = false; }
      else if (!held_) return Press::Short;
    }
    if (down_ && !held_ && uint32_t(now - pressed_) >= 3000) {
      held_ = true;
      return Press::Long;
    }
    return Press::None;
  }
};
// Solar/lunar longitude approximation with the dominant orbital perturbations.
// Unlike a constant synodic month this follows the changing lunar orbital speed.
// Returns elongation / 360: 0=new, .25=first quarter, .5=full, .75=last quarter.
// Compared with US Naval Observatory primary-phase times in the native tests.
double moonPhase(int64_t unixSeconds);
struct Frame {
  uint8_t pixels[256] = {};
  bool needsGrayscale() const {
    for (auto pixel : pixels) if (pixel != 0 && pixel != 255) return true;
    return false;
  }
  void clear() { for (auto &p : pixels) p = 0; }
  void dot(int x, int y, uint8_t brightness = 255) {
    if (x >= 0 && x < 16 && y >= 0 && y < 16) pixels[y * 16 + x] = brightness;
  }
};
// 16-level PWM: an entire grayscale cycle completes at 500 Hz, not 125 Hz.
constexpr unsigned GRAY_LEVELS = 16;
inline unsigned grayDuty(uint8_t brightness) { return (unsigned(brightness) * GRAY_LEVELS + 127) / 255; }
inline unsigned grayThreshold(unsigned phase) {
  unsigned reversed = 0;
  for (unsigned span = GRAY_LEVELS; span > 1; span >>= 1) {
    reversed = (reversed << 1) | (phase & 1);
    phase >>= 1;
  }
  return reversed;
}
void text(Frame &, const char *, int x, int y);
void clock(Frame &, int hour, int minute, bool big);
void moon(Frame &, double phase, double panelWidth = 36, double panelHeight = 52,
          uint8_t darkBrightness = 16);
void weather(Frame &, int temperature, int wttrCode);
} // namespace lamp
