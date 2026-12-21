#include "SignedMqttTopics.hpp"
#include <cassert>
#include <string_view>

struct Config {
  std::string_view lwtTopic = "reader/status";
  std::string_view lockStateTopic = "reader/state";
  std::string_view lockStateCmd = "reader/set_state";
  std::string_view lockCStateCmd = "reader/set_current_state";
  std::string_view lockTStateCmd = "reader/set_target_state";
  std::string_view btrLvlCmdTopic = "reader/battery";
  std::string_view hkAltActionTopic = "reader/alt_action";
  std::string_view lockCustomStateTopic = "reader/custom_state";
  std::string_view lockCustomStateCmd = "reader/set_custom_state";
  bool lockEnableCustomState = false;
};

int main() {
  constexpr std::string_view event = "reader/homekey/auth/signed";
  constexpr std::string_view challenge = "reader/homekey/auth/signed/challenge";
  Config config;
  assert(!signedTopicConflict(config, event, challenge));
  for (auto member : {&Config::lwtTopic, &Config::lockStateTopic, &Config::lockStateCmd,
                      &Config::lockCStateCmd, &Config::lockTStateCmd, &Config::btrLvlCmdTopic,
                      &Config::hkAltActionTopic}) {
    for (auto topic : {event, challenge}) {
      Config conflicting;
      conflicting.*member = topic;
      assert(signedTopicConflict(conflicting, event, challenge));
    }
  }
  for (auto member : {&Config::lockCustomStateTopic, &Config::lockCustomStateCmd}) {
    for (auto topic : {event, challenge}) {
      Config conflicting;
      conflicting.*member = topic;
      assert(!signedTopicConflict(conflicting, event, challenge));
      conflicting.lockEnableCustomState = true;
      assert(signedTopicConflict(conflicting, event, challenge));
    }
  }
}
