#include "starfield.h"
#include <algorithm>
#include <cmath>
namespace lamp {
uint32_t Starfield::random() {
  random_ ^= random_ << 13; random_ ^= random_ >> 17; random_ ^= random_ << 5;
  return random_;
}
void Starfield::clear() {
  for (auto &star : stars_) star = {};
  haveBeat_ = false; lastBeat_ = 0; interval_ = 600; loudness_ = 0;
  haveSampleSpawn_ = false; lastSampleSpawn_ = 0;
}
unsigned Starfield::count() const {
  unsigned total = 0;
  for (const auto &star : stars_) if (star.lifetime) ++total;
  return total;
}
void Starfield::expire(uint32_t now) {
  for (auto &star : stars_)
    if (star.lifetime && uint32_t(now - star.born) >= star.lifetime) star.lifetime = 0;
}
void Starfield::spawn(uint32_t now) {
  unsigned slot = CAPACITY;
  for (unsigned i = 0; i < CAPACITY; ++i) if (!stars_[i].lifetime) { slot = i; break; }
  if (slot == CAPACITY) {
    // When the sky fills, replace its dimmest star rather than cutting a
    // freshly lit dot short. The fixed pool still bounds memory use.
    unsigned faintest = 256;
    for (unsigned i = 0; i < CAPACITY; ++i) {
      const auto &star = stars_[i];
      unsigned remaining = star.lifetime - uint32_t(now - star.born);
      unsigned level = unsigned(star.brightness) * remaining / star.lifetime;
      if (level < faintest) { faintest = level; slot = i; }
    }
  }
  uint8_t cell;
  cell = uint8_t(random());
  for (unsigned tries = 0; ; ++tries, ++cell) {
    bool occupied = false;
    for (unsigned i = 0; i < CAPACITY; ++i)
      if (i != slot && stars_[i].lifetime && stars_[i].cell == cell) occupied = true;
    if (!occupied) break;
    if (tries >= 255) return;
  }
  // Incoming loudness is already dB-scaled by Sendspin. Capture it per star,
  // with small random variation, rather than flashing the whole sky together.
  unsigned level = unsigned(std::sqrt(float(loudness_) / 65535.0f) * 255.0f);
  level = level * (80 + random() % 21) / 100;
  stars_[slot] = {now, uint16_t(1800 + random() % 2001), cell, uint8_t(level)};
}
void Starfield::beat(uint32_t now, bool downbeat) {
  expire(now);
  if (haveBeat_) {
    uint32_t elapsed = now - lastBeat_;
    if (elapsed < 100) return; // duplicate/onset bursts cannot flood the screen
    if (elapsed <= 2500) interval_ = (interval_ + elapsed * 3) / 4;
    else interval_ = 1000;
  }
  haveBeat_ = true; lastBeat_ = now;
  if (loudness_ < 512) return; // silence: no invented activity
  const unsigned milliseconds = std::max<uint32_t>(interval_, 250);
  unsigned burst = std::clamp(2000u / milliseconds, 2u, 8u);
  if (downbeat) ++burst;
  burst *= 5;
  for (unsigned i = 0; i < burst; ++i) spawn(now);
}
void Starfield::sample(uint32_t now, uint16_t level) {
  loudness_ = level;
  expire(now);
  if (level < 512) return;
  // Sustained music has loudness but may have no detected transients. Only
  // fresh server samples drive this gentle fill; a stalled stream cannot
  // generate stars forever from a cached nonzero level.
  if (haveBeat_ && uint32_t(now - lastBeat_) < 600) return;
  if (haveSampleSpawn_ && uint32_t(now - lastSampleSpawn_) < 400) return;
  haveSampleSpawn_ = true; lastSampleSpawn_ = now;
  for (unsigned i = 0; i < 2; ++i) spawn(now);
}
void Starfield::draw(Frame &frame, uint32_t now) {
  expire(now);
  for (const auto &star : stars_) {
    if (!star.lifetime) continue;
    unsigned remaining = star.lifetime - uint32_t(now - star.born);
    unsigned level = (unsigned(star.brightness) * remaining + star.lifetime - 1) / star.lifetime;
    frame.dot(star.cell % 16, star.cell / 16, uint8_t(level));
  }
}
} // namespace lamp
