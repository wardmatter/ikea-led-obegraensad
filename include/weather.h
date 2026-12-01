#pragma once
#include <cstdint>
struct WeatherReading {
  bool valid = false;
  int temperature = 0;
  int code = 0;
  uint32_t updated = 0;
};
bool weatherBegin();
bool weatherNetworkReady();
void weatherRequest();
WeatherReading weatherReading();

void weatherEnable(bool enabled);
bool weatherBusy();
