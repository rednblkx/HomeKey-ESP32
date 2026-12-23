#pragma once
/**
 * @file GrowProtocol.hpp
 * @brief Pure (hardware independent) packet framing for GROW fingerprint modules (R503, R307, ...).
 *
 * Frame layout (all multi-byte fields big endian):
 *   0xEF01 | address (4) | PID (1) | length (2) | payload (length-2) | checksum (2)
 * `length` counts payload + checksum. `checksum` is the 16-bit sum of PID, both length
 * bytes and all payload bytes.
 *
 * Kept free of ESP-IDF includes so it can be unit-tested on a host (see test_host/).
 */
#include <cstddef>
#include <cstdint>
#include <vector>

namespace grow {

inline constexpr uint8_t  HEADER_HI = 0xEF;
inline constexpr uint8_t  HEADER_LO = 0x01;
inline constexpr uint32_t DEFAULT_ADDRESS = 0xFFFFFFFF;
inline constexpr size_t   MAX_PAYLOAD = 256;  // sanity limit; real replies are < 40 bytes

enum Pid : uint8_t {
  PID_COMMAND = 0x01,
  PID_DATA    = 0x02,
  PID_ACK     = 0x07,
  PID_END     = 0x08,
};

enum Cmd : uint8_t {
  CMD_GEN_IMG          = 0x01,  // capture finger image
  CMD_IMG2TZ           = 0x02,  // image -> character buffer (arg: buffer 1|2)
  CMD_SEARCH           = 0x04,  // search library (args: buffer, start page, page count)
  CMD_REG_MODEL        = 0x05,  // merge buffers 1+2 into a template
  CMD_STORE            = 0x06,  // store template (args: buffer, page id)
  CMD_DELETE_CHAR      = 0x0C,  // delete templates (args: page id, count)
  CMD_EMPTY            = 0x0D,  // delete the whole library
  CMD_VERIFY_PASSWORD  = 0x13,  // handshake (arg: 4 byte password, default 0)
  CMD_WRITE_NOTEPAD    = 0x18,  // args: page 0..15, 32 bytes
  CMD_READ_NOTEPAD     = 0x19,  // arg: page 0..15, returns 32 bytes
  CMD_TEMPLATE_NUM     = 0x1D,  // number of stored templates
  CMD_READ_INDEX_TABLE = 0x1F,  // bitmap of used slots (arg: page 0..3)
  CMD_AURA_LED         = 0x35,  // R503 LED ring (args: control, speed, colour, count)
};

// Confirmation codes (first payload byte of an ACK packet).
enum Conf : uint8_t {
  CONF_OK              = 0x00,
  CONF_PACKET_ERROR    = 0x01,
  CONF_NO_FINGER       = 0x02,
  CONF_ENROLL_FAILED   = 0x03,
  CONF_IMAGE_MESSY     = 0x06,
  CONF_FEW_FEATURES    = 0x07,
  CONF_NO_MATCH        = 0x08,
  CONF_NOT_FOUND       = 0x09,
  CONF_MERGE_FAILED    = 0x0A,
  CONF_BAD_LOCATION    = 0x0B,
  CONF_DELETE_FAILED   = 0x10,
  CONF_EMPTY_FAILED    = 0x11,
  CONF_WRONG_PASSWORD  = 0x13,
  CONF_NO_VALID_IMAGE  = 0x15,
  CONF_FLASH_ERROR     = 0x18,
  // Local pseudo codes, never sent by the sensor.
  CONF_LOCAL_TIMEOUT   = 0xFE,
  CONF_LOCAL_BAD_REPLY = 0xFF,
};

// R503 LED ring control values.
enum LedControl : uint8_t {
  LED_BREATHING = 1,
  LED_FLASHING  = 2,
  LED_ON        = 3,
  LED_OFF       = 4,
  LED_FADE_IN   = 5,
  LED_FADE_OUT  = 6,
};
enum LedColor : uint8_t {
  LED_RED    = 1,
  LED_BLUE   = 2,
  LED_PURPLE = 3,
};

struct Packet {
  uint8_t pid = 0;
  std::vector<uint8_t> payload;  // without checksum
};

enum class ParseResult { Ok, NeedMore, Bad };

/** Build a complete frame for the given packet id and payload. */
inline std::vector<uint8_t> build(uint8_t pid, const uint8_t* payload, size_t len,
                                  uint32_t address = DEFAULT_ADDRESS) {
  std::vector<uint8_t> out;
  out.reserve(11 + len);
  out.push_back(HEADER_HI);
  out.push_back(HEADER_LO);
  out.push_back(uint8_t(address >> 24));
  out.push_back(uint8_t(address >> 16));
  out.push_back(uint8_t(address >> 8));
  out.push_back(uint8_t(address));
  out.push_back(pid);
  const uint16_t length = uint16_t(len + 2);
  out.push_back(uint8_t(length >> 8));
  out.push_back(uint8_t(length));
  uint32_t sum = pid + (length >> 8) + (length & 0xFF);
  for (size_t i = 0; i < len; ++i) {
    out.push_back(payload[i]);
    sum += payload[i];
  }
  out.push_back(uint8_t(sum >> 8));
  out.push_back(uint8_t(sum));
  return out;
}

/**
 * Try to parse one frame from the start of `buf`. Bytes before a 0xEF01 header are skipped.
 * On Ok, `consumed` is the number of bytes used including skipped garbage.
 * NeedMore: wait for more bytes. Bad: header found but length/checksum invalid
 * (`consumed` then covers the garbage so the caller may drop it and retry).
 */
inline ParseResult parse(const uint8_t* buf, size_t len, Packet& out, size_t& consumed) {
  consumed = 0;
  size_t start = 0;
  while (start + 1 < len && !(buf[start] == HEADER_HI && buf[start + 1] == HEADER_LO)) {
    ++start;
  }
  if (start + 1 >= len) {
    // Keep a possible lone 0xEF at the end for the next call.
    consumed = (len > 0 && buf[len - 1] == HEADER_HI) ? len - 1 : len;
    return ParseResult::NeedMore;
  }
  const size_t avail = len - start;
  if (avail < 9) { consumed = start; return ParseResult::NeedMore; }
  const uint8_t pid = buf[start + 6];
  const uint16_t length = uint16_t((buf[start + 7] << 8) | buf[start + 8]);
  if (length < 2 || length - 2 > MAX_PAYLOAD) { consumed = start + 2; return ParseResult::Bad; }
  const size_t total = 9 + length;
  if (avail < total) { consumed = start; return ParseResult::NeedMore; }
  const size_t payloadLen = length - 2;
  uint32_t sum = pid + buf[start + 7] + buf[start + 8];
  for (size_t i = 0; i < payloadLen; ++i) sum += buf[start + 9 + i];
  const uint16_t rx = uint16_t((buf[start + 9 + payloadLen] << 8) | buf[start + 10 + payloadLen]);
  if (uint16_t(sum) != rx) { consumed = start + total; return ParseResult::Bad; }
  out.pid = pid;
  out.payload.assign(buf + start + 9, buf + start + 9 + payloadLen);
  consumed = start + total;
  return ParseResult::Ok;
}

}  // namespace grow
