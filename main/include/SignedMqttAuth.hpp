#pragma once
#include "sdkconfig.h"
#ifdef CONFIG_HOMEKEY_SIGNED_MQTT_AUTH
#include <array>
#include <mutex>
#include <string>
#include <vector>
#include <sodium/crypto_sign.h>

// The MQTT task supplies challenges; the NFC event task signs successful taps.
class SignedMqttAuth {
public:
    ~SignedMqttAuth();
    bool begin();
    void disconnect();
    void challenge(const std::string& value);
    std::string sign(const std::vector<uint8_t>& issuer,
                     const std::vector<uint8_t>& endpoint,
                     const std::vector<uint8_t>& reader);
private:
    std::mutex mutex_;
    std::array<unsigned char, crypto_sign_SECRETKEYBYTES> secret_{};
    bool ready_ = false;
    std::string challenge_;
};
#endif
