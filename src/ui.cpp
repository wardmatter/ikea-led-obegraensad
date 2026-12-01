#include "core.h"
#include "signs.h"
#include <cstdio>
#include <cstring>

namespace lamp {
// Compact 3x5 uppercase font: rows packed into the low 15 bits.
static constexpr uint16_t glyphs[] = {
  0b111101101101111,0b010110010010111,0b111001111100111,
  0b111001111001111,0b101101111001001,0b111100111001111,
  0b111100111101111,0b111001010010010,0b111101111101111,
  0b111101111001111,
  0b010101111101101,0b110101110101110,0b111100100100111,
  0b110101101101110,0b111100110100111,0b111100110100100,
  0b111100101101111,0b101101111101101,0b111010010010111,
  0b001001001101111,0b101101110101101,0b100100100100111,
  0b101111111101101,0b101111111111101,0b111101101101111,
  0b111101111100100,0b111101101111001,0b110101110101101,
  0b111100111001111,0b111010010010010,0b101101101101111,
  0b101101101101010,0b101101111111101,0b101101010101101,
  0b101101010010010,0b111001010100111
};
static uint16_t glyph(char c) {
  if (c >= '0' && c <= '9') return glyphs[c - '0'];
  if (c >= 'A' && c <= 'Z') return glyphs[c - 'A' + 10];
  if (c == '-') return 0b000000111000000;
  if (c == ':') return 0b000010000010000;
  if (c == '.') return 0b000000000000010;
  if (c == '?') return 0b111001010000010;
  return 0;
}
void text(Frame &f, const char *s, int x, int y) {
  for (; *s; ++s, x += 4) {
    uint16_t g = glyph(*s);
    for (int row = 0; row < 5; ++row)
      for (int col = 0; col < 3; ++col)
        if (g & (1 << (14 - row * 3 - col))) f.dot(x + col, y + row);
  }
}
// Original Screen.drawCharacter/readBytes behavior, without plugin/web dependencies.
static void bitmap(Frame &f, int x, int y, const uint8_t *bytes, unsigned count,
                   unsigned width, uint8_t brightness = 255) {
  for (unsigned bit = 0; bit < count * 8; ++bit)
    f.dot(x + bit % width, y + bit / width,
          bytes[bit / 8] & (0x80 >> (bit % 8)) ? brightness : 0);
}
static void smallNumber(Frame &f, int x, int y, unsigned value) {
  bitmap(f, x, y, original::smallNumbers[value % 10], 3, 4);
}
static void pair(Frame &f, int x, int y, unsigned value) {
  smallNumber(f, x, y, value / 10); smallNumber(f, x + 5, y, value % 10);
}
void clock(Frame &f, int hour, int minute, bool big) {
  if (!big) { pair(f, 3, 2, hour); pair(f, 3, 8, minute); return; }
  // Original BigClockPlugin: 8x7 digit bitmaps, HH at y=0, MM at y=8.
  // Hours below ten have no leading zero and sit in the right-hand cell.
  if (hour >= 10) bitmap(f, 0, 0, original::bigNumbers[hour / 10], 7, 8);
  bitmap(f, 8, 0, original::bigNumbers[hour % 10], 7, 8);
  bitmap(f, 0, 8, original::bigNumbers[minute / 10], 7, 8);
  bitmap(f, 8, 8, original::bigNumbers[minute % 10], 7, 8);
}
double moonPhase(int64_t unixSeconds) {
  constexpr double pi = 3.141592653589793;
  const double t = (double(unixSeconds) / 86400 + 2440587.5 - 2451545.0) / 36525;
  auto sinDegrees = [](double angle) { return std::sin(std::remainder(angle, 360.0) * pi / 180); };
  const double t2 = t * t;
  const double sunMean = 280.46646 + 36000.76983 * t + .0003032 * t2;
  const double sunAnomaly = 357.5291092 + 35999.0502909 * t - .0001536 * t2;
  const double moonMean = 218.3164477 + 481267.88123421 * t - .0015786 * t2;
  const double elongation = 297.8501921 + 445267.1114034 * t - .0018819 * t2;
  const double moonAnomaly = 134.9633964 + 477198.8675055 * t + .0087414 * t2;
  const double latitudeArgument = 93.2720950 + 483202.0175233 * t - .0036539 * t2;
  const double sunLongitude = sunMean +
      (1.914602 - .004817 * t - .000014 * t2) * sinDegrees(sunAnomaly) +
      (.019993 - .000101 * t) * sinDegrees(2 * sunAnomaly) + .000289 * sinDegrees(3 * sunAnomaly);
  const double moonLongitude = moonMean +
      6.289 * sinDegrees(moonAnomaly) + 1.274 * sinDegrees(2 * elongation - moonAnomaly) +
      .658 * sinDegrees(2 * elongation) + .214 * sinDegrees(2 * moonAnomaly) -
      .186 * sinDegrees(sunAnomaly) - .114 * sinDegrees(2 * latitudeArgument) +
      .059 * sinDegrees(2 * elongation - 2 * moonAnomaly) +
      .057 * sinDegrees(2 * elongation - sunAnomaly - moonAnomaly) +
      .053 * sinDegrees(2 * elongation + moonAnomaly) + .046 * sinDegrees(2 * elongation - sunAnomaly) +
      .041 * sinDegrees(sunAnomaly - moonAnomaly) - .035 * sinDegrees(elongation) -
      .031 * sinDegrees(sunAnomaly + moonAnomaly) - .015 * sinDegrees(2 * latitudeArgument - 2 * elongation) +
      .011 * sinDegrees(moonAnomaly - 4 * elongation);
  double phase = std::fmod((moonLongitude - sunLongitude) / 360, 1.0);
  return phase < 0 ? phase + 1 : phase;
}
void moon(Frame &f, double phase, double panelWidth, double panelHeight, uint8_t darkBrightness) {
  if (panelWidth <= 0 || panelHeight <= 0) return;
  phase -= std::floor(phase);
  constexpr double pi = 3.141592653589793;
  const double terminator = std::cos(phase * 2 * pi);
  // Pixel centers are separated by 36/16 cm horizontally and 52/16 cm
  // vertically. Rasterize a physical circle, not a circle in grid coordinates.
  const double pitchX = panelWidth / 16, pitchY = panelHeight / 16;
  const double radius = std::fmin(panelWidth, panelHeight) * 7 / 16;
  for (int y = 0; y < 16; ++y) {
    const double dy = (y - 7.5) * pitchY;
    if (std::abs(dy) >= radius) continue;
    const double edge = std::sqrt(radius * radius - dy * dy);
    for (int x = 0; x < 16; ++x) {
      const double dx = (x - 7.5) * pitchX;
      if (std::abs(dx) > edge) continue;
      bool lit = phase < .5 ? dx >= terminator * edge : dx <= -terminator * edge;
      f.dot(x, y, lit ? 255 : darkBrightness);
    }
  }

}
void weather(Frame &f, int temp, int code) {
  // Original WeatherPlugin's wttr.in/WorldWeatherOnline groups and positions.
  int icon = 0, iconY = 1, tempY = 10;
  switch (code) {
    case 200: case 386: case 389: case 392: case 395: icon = 1; break;
    case 176: case 293: case 296: case 299: case 302: case 305: case 308:
    case 311: case 314: case 353: case 356: case 359: case 263: case 266:
    case 281: case 284: case 185: icon = 4; break;
    case 179: case 227: case 323: case 326: case 329: case 332: case 335:
    case 338: case 368: case 371: case 230: case 350: icon = 5; break;
    case 143: case 248: case 260: icon = 6; iconY = 2; break;
    case 113: icon = 2; tempY = 9; break;
    case 119: case 122: iconY = 2; tempY = 9; break;
    case 116: icon = 3; iconY = 2; break;
  }
  constexpr unsigned iconBytes[] = {10,16,10,12,16,16,12};
  bitmap(f, 0, iconY, original::weatherIcons[icon], iconBytes[icon], 16, 100);
  // Preserve the original degree sign, minus sign and digit spacing.
  if (temp >= 10) {
    bitmap(f, 9, tempY, original::degreeSymbol, 3, 4, 50);
    pair(f, 1, tempY, unsigned(temp));
  } else if (temp <= -10) {
    bitmap(f, 0, tempY, original::minusSymbol, 3, 4);
    bitmap(f, 11, tempY, original::degreeSymbol, 3, 4, 50);
    pair(f, 3, tempY, unsigned(-temp));
  } else if (temp >= 0) {
    bitmap(f, 7, tempY, original::degreeSymbol, 3, 4, 50);
    smallNumber(f, 4, tempY, unsigned(temp));
  } else {
    bitmap(f, 0, tempY, original::minusSymbol, 3, 4);
    bitmap(f, 9, tempY, original::degreeSymbol, 3, 4, 50);
    smallNumber(f, 3, tempY, unsigned(-temp));
  }
}
} // namespace lamp
