#include "matter_light.h"
#include "sendspin_stars.h"
#include <app/clusters/mode-select-server/supported-modes-manager.h>

namespace sensitivity = chip::app::Clusters::BooleanStateConfiguration;
namespace ms = chip::app::Clusters::ModeSelect;
using Status = chip::Protocols::InteractionModel::Status;
using Option = ms::Structs::ModeOptionStruct::Type;

// No factory-partition dependency: labels and supported values live in flash.
class Modes final : public ms::SupportedModesManager {
  Option options_[lamp::MODE_COUNT];
  Option viz_[2];
  chip::EndpointId endpoint_ = chip::kInvalidEndpointId, vizEndpoint_ = chip::kInvalidEndpointId;
  template<size_t N>
  static void fill(Option (&options)[N], const char *const (&labels)[N]) {
    for (unsigned i = 0; i < N; ++i) {
      options[i].mode = i;
      options[i].label = chip::CharSpan::fromCharString(labels[i]);
    }
  }
public:
  void begin(chip::EndpointId endpoint) {
    endpoint_ = endpoint;
    const char *labels[] = {"Big Clock", "Small Clock", "Weather", "Moon", "Sendspin Stars", "Sendspin Circles"};
    fill(options_, labels);
  }
  void beginViz(chip::EndpointId endpoint) {
    vizEndpoint_ = endpoint;
    const char *labels[] = {"Stars", "Circles"};
    fill(viz_, labels);
  }
  ModeOptionsProvider getModeOptionsProvider(chip::EndpointId endpoint) const override {
    if (endpoint == endpoint_) return {options_, options_ + lamp::MODE_COUNT};
    if (endpoint == vizEndpoint_) return {viz_, viz_ + 2};
    return {};
  }
  Status getModeOptionByMode(chip::EndpointId endpoint, uint8_t mode, const Option **option) const override {
    const auto options = getModeOptionsProvider(endpoint);
    if (!options.begin() || mode >= options.end() - options.begin()) return Status::InvalidValue;
    *option = options.begin() + mode;
    return Status::Success;
  }
};
static Modes supportedModes;

static bool addSensitivity(esp_matter::endpoint_t *endpoint) {
  namespace model = esp_matter::cluster::boolean_state_configuration;
  model::config_t config;
  auto *cluster = model::create(endpoint, &config, esp_matter::CLUSTER_FLAG_SERVER);
  if (!cluster) return false;
  // The SDK feature helper hardcodes the current attribute's initial value
  // to zero. Create its attributes with the factory default of four instead.
  esp_matter_attr_val_t featureMap;
  auto *featureAttribute = esp_matter::attribute::get(cluster, sensitivity::Attributes::FeatureMap::Id);
  if (!featureAttribute || esp_matter::attribute::get_val(featureAttribute, &featureMap) != ESP_OK)
    return false;
  featureMap.val.u32 |= model::feature::sensitivity_level::get_id();
  const auto result = esp_matter::attribute::set_val(featureAttribute, &featureMap, false);
  if (result != ESP_OK && result != ESP_ERR_NOT_FINISHED) return false;
  return model::attribute::create_current_sensitivity_level(cluster, SENDSPIN_DEFAULT_SENSITIVITY)
      && model::attribute::create_supported_sensitivity_levels(cluster, SENDSPIN_SENSITIVITY_LEVELS)
      && model::attribute::create_default_sensitivity_level(cluster, SENDSPIN_DEFAULT_SENSITIVITY);
}

bool LampLight::beginWithModes(const lamp::State &state, ModeCallback callback) {
  if (!begin(state.on, state.brightness)) return false;
  modeCallback_ = callback;
  auto endpoint = esp_matter::endpoint::get(esp_matter::node::get(), getEndPointId());
  esp_matter::cluster::mode_select::config_t config;
  snprintf(config.description, sizeof(config.description), "Display mode");
  config.current_mode = static_cast<uint8_t>(state.mode);
  if (!esp_matter::cluster::mode_select::create(endpoint, &config, esp_matter::CLUSTER_FLAG_SERVER)) return false;
  if (!addSensitivity(endpoint)) return false;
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
  if (endpoint == getEndPointId() && cluster == sensitivity::Id &&
      attribute == sensitivity::Attributes::CurrentSensitivityLevel::Id)
    return sendspinSetSensitivity(value->val.u8);
  if (endpoint == getEndPointId() && cluster == ms::Id && attribute == ms::Attributes::CurrentMode::Id) {
    if (value->val.u8 >= lamp::MODE_COUNT) return false;
    if (modeCallback_) modeCallback_(static_cast<lamp::Mode>(value->val.u8));
    return true;
  }
  return MatterDimmableLight::attributeChangeCB(endpoint, cluster, attribute, value);
}

bool SendspinDefault::begin(uint8_t initial) {
  esp_matter::endpoint::mode_select::config_t config;
  auto &mode = config.mode_select;
  snprintf(mode.description, sizeof(mode.description), "Sendspin visualizer");
  mode.current_mode = initial < 2 ? initial : 0;
  choice_.store(mode.current_mode);
  auto *endpoint = esp_matter::endpoint::mode_select::create(esp_matter::node::get(), &config, 0, this);
  if (!endpoint) return false;
  setEndPointId(esp_matter::endpoint::get_id(endpoint));
  supportedModes.beginViz(getEndPointId());
  return true;
}

bool SendspinDefault::attributeChangeCB(uint16_t endpoint, uint32_t cluster, uint32_t attribute,
                                        esp_matter_attr_val_t *value) {
  if (endpoint != getEndPointId()) return false;
  if (cluster == ms::Id && attribute == ms::Attributes::CurrentMode::Id) {
    if (value->val.u8 >= 2) return false;
    choice_.store(value->val.u8);
  }
  return true;
}
