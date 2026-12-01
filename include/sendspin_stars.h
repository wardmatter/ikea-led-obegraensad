#pragma once
#include <cstdint>
namespace lamp { struct Frame; }
bool sendspinStarsBegin();
void sendspinStarsEnable(bool enabled);
void sendspinStarsPoll();
void sendspinStarsDraw(lamp::Frame &frame, uint32_t now, bool bars);
bool sendspinStarsBusy();
void sendspinStarsDiagnostics();
// A separate Sendspin pairing code, not the Matter commissioning code.
bool sendspinStarsPairingCode(char (&out)[8]);

bool sendspinStarsPlaying();
