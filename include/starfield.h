#pragma once
#include "core.h"
#include <cstdint>

namespace lamp {
// Fixed memory, unique positions and random expiration. Audio callbacks do not
// draw: the main loop alone owns this renderer and its random generator.
class Starfield {
public:
  static constexpr unsigned CAPACITY = 240;
  explicit Starfield(uint32_t seed = 0x8a41c729) : random_(seed ? seed : 1) {}
  void clear();
  void setLoudness(uint16_t level) { loudness_ = level; }
  void sample(uint32_t now, uint16_t level);
  void beat(uint32_t now, bool downbeat = false);
  void draw(Frame &frame, uint32_t now);
  unsigned count() const;
  uint32_t beatInterval() const { return interval_; }
private:
  struct Star { uint32_t born = 0; uint16_t lifetime = 0; uint8_t cell = 0, brightness = 0; };
  Star stars_[CAPACITY] = {};
  uint32_t random_, lastBeat_ = 0, interval_ = 600;
  uint16_t loudness_ = 0;
  uint32_t lastSampleSpawn_ = 0;
  bool haveSampleSpawn_ = false;
  bool haveBeat_ = false;
  uint32_t random();
  void expire(uint32_t now);
  void spawn(uint32_t now);
};
} // namespace lamp
