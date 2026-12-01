#pragma once
#include "core.h"
void displayBegin();
void displayShow(const lamp::Frame &frame);
void displayBrightness(uint8_t brightness);

struct DisplayTiming { uint32_t frames = 0, busySkips = 0, maxGapUs = 0, staticHolds = 0; };
DisplayTiming displayTiming();
