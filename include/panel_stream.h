#pragma once
#include "core.h"
#include <cstring>
namespace lamp::panel {
// Physical shift-register order from the original ph1p firmware.
inline constexpr uint8_t positions[256] = {
  15,14,13,12,11,10,9,8,24,25,26,27,28,29,30,31,
  7,6,5,4,3,2,1,0,16,17,18,19,20,21,22,23,
  39,38,37,36,35,34,33,32,48,49,50,51,52,53,54,55,
  47,46,45,44,43,42,41,40,56,57,58,59,60,61,62,63,
  79,78,77,76,75,74,73,72,88,89,90,91,92,93,94,95,
  71,70,69,68,67,66,65,64,80,81,82,83,84,85,86,87,
  103,102,101,100,99,98,97,96,112,113,114,115,116,117,118,119,
  111,110,109,108,107,106,105,104,120,121,122,123,124,125,126,127,
  143,142,141,140,139,138,137,136,152,153,154,155,156,157,158,159,
  135,134,133,132,131,130,129,128,144,145,146,147,148,149,150,151,
  167,166,165,164,163,162,161,160,176,177,178,179,180,181,182,183,
  175,174,173,172,171,170,169,168,184,185,186,187,188,189,190,191,
  207,206,205,204,203,202,201,200,216,217,218,219,220,221,222,223,
  199,198,197,196,195,194,193,192,208,209,210,211,212,213,214,215,
  231,230,229,228,227,226,225,224,240,241,242,243,244,245,246,247,
  239,238,237,236,235,234,233,232,248,249,250,251,252,253,254,255
};

// Spread the PWM phase spatially so a weather icon does not switch every
// dim LED together. This leaves each pixel's brightness/duty unchanged.
inline unsigned pwmOffset(unsigned x, unsigned y) {
  return (x * 5 + y * 3) & (GRAY_LEVELS - 1);
}
inline void encode(const Frame &frame, uint32_t (&planes)[GRAY_LEVELS][8],
                   unsigned rotation = 0, bool stagger = true) {
  std::memset(planes, 0, sizeof(planes));
  for (unsigned i = 0; i < 256; ++i) {
    unsigned x = positions[i] % 16, y = positions[i] / 16;
    for (unsigned r = 0; r < (rotation % 4); ++r) {
      const unsigned oldX = x;
      x = y; y = 15 - oldX;
    }
    unsigned duty = grayDuty(frame.pixels[y * 16 + x]);
    unsigned offset = stagger ? pwmOffset(x, y) : 0;
    for (unsigned phase = 0; phase < GRAY_LEVELS; ++phase) {
      unsigned slot = (phase + offset) & (GRAY_LEVELS - 1);
      if (duty > grayThreshold(slot))
        reinterpret_cast<uint8_t *>(planes[phase])[i / 8] |= 0x80 >> (i % 8);
    }
  }
}
} // namespace lamp::panel
