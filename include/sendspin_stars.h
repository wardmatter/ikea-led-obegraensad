#pragma once
#include <cstdint>
namespace lamp { struct Frame; }
constexpr uint8_t SENDSPIN_SENSITIVITY_LEVELS = 10;
constexpr uint8_t SENDSPIN_DEFAULT_SENSITIVITY = 4;
bool sendspinSetSensitivity(uint8_t level);
bool sendspinStarsBegin();
void sendspinStarsEnable(bool enabled);
void sendspinStarsPoll();
void sendspinStarsDraw(lamp::Frame &frame, uint32_t now, bool circles);
bool sendspinStarsBusy();
void sendspinStarsDiagnostics();
// A separate Sendspin pairing code, not the Matter commissioning code.
bool sendspinStarsPairingCode(char (&out)[8]);

bool sendspinStarsPlaying();
