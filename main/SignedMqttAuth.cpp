#include "SignedMqttAuth.hpp"
#ifdef CONFIG_HOMEKEY_SIGNED_MQTT_AUTH
#include "JsonGuard.hpp"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_random.h"
#include "nvs.h"
#include <sodium.h>
#include <algorithm>

namespace {
constexpr const char* TAG = "SignedMqttAuth";
constexpr const char* DOMAIN = "HomeKey-ESP32 signed-auth v1";
std::string hex(const unsigned char* bytes, size_t size) {
    std::vector<char> buffer(size * 2 + 1);
    sodium_bin2hex(buffer.data(), buffer.size(), bytes, size);
    return std::string(buffer.data(), size * 2);
}
bool validChallenge(const std::string& value) {
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
}

SignedMqttAuth::~SignedMqttAuth() {
    disconnect();
}

bool SignedMqttAuth::begin() {
    std::lock_guard<std::mutex> guard(mutex_);
    ready_ = false;
    challenge_.clear();
    sodium_memzero(secret_.data(), secret_.size());
    if (sodium_init() < 0) return false;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("hk_signed", NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Cannot open signing key storage: %s", esp_err_to_name(err));
        return false;
    }
    std::array<unsigned char, crypto_sign_SEEDBYTES> seed{};
    size_t size = seed.size();
    err = nvs_get_blob(handle, "seed", seed.data(), &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        // ESP32 hardware RNG has full entropy while the Wi-Fi radio is active.
        // Do not create a new key on an Ethernet-only connection.
        wifi_ap_record_t ap{};
        if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
            ESP_LOGE(TAG, "Connect to Wi-Fi to provision the signing key");
            nvs_close(handle);
            return false;
        }
        esp_fill_random(seed.data(), seed.size());
        size = seed.size();
        err = nvs_set_blob(handle, "seed", seed.data(), seed.size());
        if (err == ESP_OK) err = nvs_commit(handle);
    }
    nvs_close(handle);
    std::array<unsigned char, crypto_sign_PUBLICKEYBYTES> publicKey{};
    if (err == ESP_OK && size == seed.size()) {
        ready_ = crypto_sign_seed_keypair(publicKey.data(), secret_.data(), seed.data()) == 0;
    }
    sodium_memzero(seed.data(), seed.size());
    if (!ready_) {
        sodium_memzero(secret_.data(), secret_.size());
        ESP_LOGE(TAG, "Signing key unavailable; signed authorization disabled");
        return false;
    }
    ESP_LOGI(TAG, "Signing public key (pin via trusted console): %s",
             hex(publicKey.data(), publicKey.size()).c_str());
    return true;
}

void SignedMqttAuth::disconnect() {
    std::lock_guard<std::mutex> guard(mutex_);
    ready_ = false;
    challenge_.clear();
    sodium_memzero(secret_.data(), secret_.size());
}

void SignedMqttAuth::challenge(const std::string& value) {
    if (!validChallenge(value)) return;
    std::lock_guard<std::mutex> guard(mutex_);
    if (ready_) challenge_ = value;
}

std::string SignedMqttAuth::sign(const std::vector<uint8_t>& issuer,
                                const std::vector<uint8_t>& endpoint,
                                const std::vector<uint8_t>& reader) {
    std::lock_guard<std::mutex> guard(mutex_);
    if (!ready_ || challenge_.empty() || issuer.size() != 8 ||
        endpoint.size() != 6 || reader.size() != 8) return {};
    const std::string i = hex(issuer.data(), issuer.size());
    const std::string e = hex(endpoint.data(), endpoint.size());
    const std::string r = hex(reader.data(), reader.size());
    const std::string c = challenge_;
    challenge_.clear();
    const std::string message = std::string(DOMAIN) + "\n" + c + "\n" + r + "\n" + i + "\n" + e;
    std::array<unsigned char, crypto_sign_BYTES> signature{};
    if (crypto_sign_detached(signature.data(), nullptr,
                             reinterpret_cast<const unsigned char*>(message.data()),
                             message.size(), secret_.data()) != 0) return {};
    return JsonBuilder::object()
        .addString("challenge", c)
        .addString("readerId", r)
        .addString("issuerId", i)
        .addString("endpointId", e)
        .addString("signature", hex(signature.data(), signature.size()))
        .toStringUnformatted();
}
#endif
