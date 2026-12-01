#include "matter_light.h"
#include <app/clusters/mode-select-server/supported-modes-manager.h>

namespace ms = chip::app::Clusters::ModeSelect;
using Status = chip::Protocols::InteractionModel::Status;
using Option = ms::Structs::ModeOptionStruct::Type;

// No factory-partition dependency: labels and supported values live in flash.
class Modes final : public ms::SupportedModesManager {
  Option options_[lamp::MODE_COUNT];
  chip::EndpointId endpoint_ = 0;
public:
  void begin(chip::EndpointId endpoint) {
    endpoint_ = endpoint;
    const char *labels[] = {"Big Clock", "Small Clock", "Weather", "Moon", "Sendspin Stars", "Sendspin Terrain"};
    for (unsigned i = 0; i < lamp::MODE_COUNT; ++i) {
      options_[i].mode = i;
      options_[i].label = chip::CharSpan::fromCharString(labels[i]);
    }
  }
  ModeOptionsProvider getModeOptionsProvider(chip::EndpointId endpoint) const override {
    if (endpoint != endpoint_) return {};
    return {options_, options_ + lamp::MODE_COUNT};
  }
  Status getModeOptionByMode(chip::EndpointId endpoint, uint8_t mode, const Option **option) const override {
    if (endpoint != endpoint_ || mode >= lamp::MODE_COUNT) return Status::InvalidValue;
    *option = &options_[mode];
    return Status::Success;
  }
};
static Modes supportedModes;

bool LampLight::beginWithModes(const lamp::State &state, ModeCallback callback) {
  if (!begin(state.on, state.brightness)) return false;
  modeCallback_ = callback;
  auto endpoint = esp_matter::endpoint::get(esp_matter::node::get(), getEndPointId());
  esp_matter::cluster::mode_select::config_t config;
  snprintf(config.description, sizeof(config.description), "Display mode");
  config.current_mode = static_cast<uint8_t>(state.mode);
  if (!esp_matter::cluster::mode_select::create(endpoint, &config, esp_matter::CLUSTER_FLAG_SERVER)) return false;
  supportedModes.begin(getEndPointId());
  ms::setSupportedModesManager(&supportedModes);
  return true;
}
bool LampLight::setMode(lamp::Mode mode) {
  if (static_cast<unsigned>(mode) >= lamp::MODE_COUNT) return false;
  esp_matter_attr_val_t value = esp_matter_uint8(static_cast<uint8_t>(mode));
  return updateAttributeVal(ms::Id, ms::Attributes::CurrentMode::Id, &value);
}
bool LampLight::attributeChangeCB(uint16_t endpoint, uint32_t cluster, uint32_t attribute,
                                esp_matter_attr_val_t *value) {
  if (endpoint == getEndPointId() && cluster == ms::Id && attribute == ms::Attributes::CurrentMode::Id) {
    if (value->val.u8 >= lamp::MODE_COUNT) return false;
    if (modeCallback_) modeCallback_(static_cast<lamp::Mode>(value->val.u8));
    return true;
  }
  return MatterDimmableLight::attributeChangeCB(endpoint, cluster, attribute, value);
}
