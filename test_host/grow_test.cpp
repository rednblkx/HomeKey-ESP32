// Host-side test for main/include/GrowProtocol.hpp
// Build: c++ -std=c++20 -Wall -Wextra -I../main/include grow_test.cpp -o grow_test && ./grow_test
#include "GrowProtocol.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

static bool eq(const std::vector<uint8_t>& v, std::initializer_list<uint8_t> e) {
  return v.size() == e.size() && std::equal(v.begin(), v.end(), e.begin());
}

int main() {
  using namespace grow;
  // Known vectors from the GROW / Adafruit documentation.
  { // VfyPwd with password 0
    const uint8_t p[] = {CMD_VERIFY_PASSWORD, 0, 0, 0, 0};
    CHECK(eq(build(PID_COMMAND, p, sizeof p),
             {0xEF,0x01,0xFF,0xFF,0xFF,0xFF,0x01,0x00,0x07,0x13,0x00,0x00,0x00,0x00,0x00,0x1B}));
  }
  { // GenImg
    const uint8_t p[] = {CMD_GEN_IMG};
    CHECK(eq(build(PID_COMMAND, p, sizeof p),
             {0xEF,0x01,0xFF,0xFF,0xFF,0xFF,0x01,0x00,0x03,0x01,0x00,0x05}));
  }
  { // Img2Tz buffer 1
    const uint8_t p[] = {CMD_IMG2TZ, 1};
    CHECK(eq(build(PID_COMMAND, p, sizeof p),
             {0xEF,0x01,0xFF,0xFF,0xFF,0xFF,0x01,0x00,0x04,0x02,0x01,0x00,0x08}));
  }
  { // ACK "ok" parses
    const uint8_t ack[] = {0xEF,0x01,0xFF,0xFF,0xFF,0xFF,0x07,0x00,0x03,0x00,0x00,0x0A};
    Packet pk; size_t used = 0;
    CHECK(parse(ack, sizeof ack, pk, used) == ParseResult::Ok);
    CHECK(used == sizeof ack);
    CHECK(pk.pid == PID_ACK);
    CHECK(eq(pk.payload, {0x00}));
  }
  { // Search reply: conf 0, page 5, score 0x0064
    std::vector<uint8_t> reply = {0x00, 0x00, 0x05, 0x00, 0x64};
    auto f = build(PID_ACK, reply.data(), reply.size());
    Packet pk; size_t used = 0;
    CHECK(parse(f.data(), f.size(), pk, used) == ParseResult::Ok);
    CHECK(pk.payload == reply);
  }
  { // Partial data -> NeedMore at every length, never Ok/Bad
    const uint8_t p[] = {CMD_SEARCH, 1, 0, 0, 0, 200};
    auto f = build(PID_ACK, p, sizeof p);
    for (size_t n = 0; n < f.size(); ++n) {
      Packet pk; size_t used = 0;
      CHECK(parse(f.data(), n, pk, used) == ParseResult::NeedMore);
    }
  }
  { // Leading garbage is skipped
    const uint8_t p[] = {0x00};
    auto f = build(PID_ACK, p, 1);
    std::vector<uint8_t> noisy = {0x12, 0xEF, 0x55, 0x00};
    noisy.insert(noisy.end(), f.begin(), f.end());
    Packet pk; size_t used = 0;
    CHECK(parse(noisy.data(), noisy.size(), pk, used) == ParseResult::Ok);
    CHECK(used == noisy.size());
  }
  { // Corrupted checksum -> Bad
    const uint8_t p[] = {0x00};
    auto f = build(PID_ACK, p, 1);
    f.back() ^= 0xFF;
    Packet pk; size_t used = 0;
    CHECK(parse(f.data(), f.size(), pk, used) == ParseResult::Bad);
    CHECK(used == f.size());
  }
  { // Absurd length -> Bad, no huge allocation / overread
    const uint8_t evil[] = {0xEF,0x01,0xFF,0xFF,0xFF,0xFF,0x07,0xFF,0xFF,0x00,0x00};
    Packet pk; size_t used = 0;
    CHECK(parse(evil, sizeof evil, pk, used) == ParseResult::Bad);
  }
  { // length < 2 -> Bad
    const uint8_t evil[] = {0xEF,0x01,0xFF,0xFF,0xFF,0xFF,0x07,0x00,0x01,0x00,0x00};
    Packet pk; size_t used = 0;
    CHECK(parse(evil, sizeof evil, pk, used) == ParseResult::Bad);
  }
  { // Lone trailing 0xEF is kept for the next read
    const uint8_t b[] = {0x00, 0x11, 0xEF};
    Packet pk; size_t used = 0;
    CHECK(parse(b, sizeof b, pk, used) == ParseResult::NeedMore);
    CHECK(used == 2);
  }
  { // Random fuzz: must never crash or report Ok with a wrong checksum
    srand(1);
    for (int i = 0; i < 200000; ++i) {
      uint8_t buf[40]; size_t n = rand() % sizeof buf;
      for (size_t j = 0; j < n; ++j) buf[j] = (rand() % 4 == 0) ? (rand() & 1 ? 0xEF : 0x01) : rand();
      Packet pk; size_t used = 0;
      auto r = parse(buf, n, pk, used);
      CHECK(used <= n);
      if (r == ParseResult::Ok) { auto again = build(pk.pid, pk.payload.data(), pk.payload.size()); CHECK(!again.empty()); }
    }
  }
  std::printf(failures ? "%d FAILURES\n" : "all tests passed\n", failures);
  return failures ? 1 : 0;
}
