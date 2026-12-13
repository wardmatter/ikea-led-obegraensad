#pragma once
#include <Matter.h>
#include <atomic>
#include "core.h"

// One dimmable-light endpoint with the standard Mode Select (0x0050) server.
class LampLight : public MatterDimmableLight {
public:
  using ModeCallback = void (*)(lamp::Mode);
  bool beginWithModes(const lamp::State &state, ModeCallback callback);
  bool setMode(lamp::Mode mode); // CHIP thread only
  bool attributeChangeCB(uint16_t endpoint, uint32_t cluster, uint32_t attribute,
                         esp_matter_attr_val_t *value) override;
private:
  ModeCallback modeCallback_ = nullptr;
};

// Separate endpoint so the default doesn't change the active display.
class SendspinDefault : public MatterEndPoint {
public:
  bool begin(uint8_t initial);
  bool attributeChangeCB(uint16_t endpoint, uint32_t cluster, uint32_t attribute,
                         esp_matter_attr_val_t *value) override;
  uint8_t choice() const { return choice_.load(); }
private:
  std::atomic<uint8_t> choice_{0};
};
