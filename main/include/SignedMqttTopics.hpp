#pragma once
#include <string_view>

// Keep both signed protocol topics separate from existing MQTT paths.
template <typename Config>
constexpr bool signedTopicConflict(const Config& config, std::string_view event,
                                   std::string_view challenge) {
  const auto conflicts = [=](std::string_view topic) {
    return topic == event || topic == challenge;
  };
  return conflicts(config.lwtTopic) || conflicts(config.lockStateTopic) ||
    conflicts(config.lockStateCmd) || conflicts(config.lockCStateCmd) ||
    conflicts(config.lockTStateCmd) || conflicts(config.btrLvlCmdTopic) ||
    conflicts(config.hkAltActionTopic) ||
    (config.lockEnableCustomState &&
      (conflicts(config.lockCustomStateTopic) || conflicts(config.lockCustomStateCmd)));
}
