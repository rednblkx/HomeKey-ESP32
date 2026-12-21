#include "SignedMqttAuth.hpp"
#ifdef CONFIG_HOMEKEY_SIGNED_MQTT_AUTH
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_random.h"
#include "nvs.h"
#include <sodium.h>
#include <algorithm>
#include <cstdio>

namespace {
constexpr const char* TAG = "SignedMqttAuth";
constexpr char DOMAIN[] = "HomeKey-ESP32 signed-auth v1";
template <size_t N>
void hex(char (&buffer)[N], const unsigned char* bytes) {
  sodium_bin2hex(buffer, N, bytes, (N - 1) / 2);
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
  char publicHex[crypto_sign_PUBLICKEYBYTES * 2 + 1];
  hex(publicHex, publicKey.data());
  ESP_LOGI(TAG, "Signing public key (pin via trusted console): %s", publicHex);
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
  char i[17], e[13], r[17];
  hex(i, issuer.data());
  hex(e, endpoint.data());
  hex(r, reader.data());
  // All fields have validated, fixed-length lowercase hex representations.
  char message[sizeof(DOMAIN) + 4 + 64 + 16 + 16 + 12];
  const int messageLen = std::snprintf(message, sizeof(message), "%s\n%s\n%s\n%s\n%s",
      DOMAIN, challenge_.c_str(), r, i, e);
  char c[65];
  std::copy_n(challenge_.c_str(), sizeof(c), c);
  challenge_.clear();
  if (messageLen != static_cast<int>(sizeof(message) - 1)) return {};
  std::array<unsigned char, crypto_sign_BYTES> signature{};
  if (crypto_sign_detached(signature.data(), nullptr,
      reinterpret_cast<const unsigned char*>(message),
      messageLen, secret_.data()) != 0) return {};
  char sig[crypto_sign_BYTES * 2 + 1];
  hex(sig, signature.data());
  // Hex-only fields cannot contain JSON escape characters.
  constexpr char format[] =
    "{\"challenge\":\"%s\",\"readerId\":\"%s\",\"issuerId\":\"%s\","
    "\"endpointId\":\"%s\",\"signature\":\"%s\"}";
  char payload[sizeof(format) - 10 + 64 + 16 + 16 + 12 + crypto_sign_BYTES * 2];
  const int payloadLen = std::snprintf(payload, sizeof(payload), format, c, r, i, e, sig);
  if (payloadLen != static_cast<int>(sizeof(payload) - 1)) return {};
  return std::string(payload, payloadLen);
}
#endif
