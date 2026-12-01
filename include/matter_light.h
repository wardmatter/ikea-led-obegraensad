#pragma once
#include <Matter.h>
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
