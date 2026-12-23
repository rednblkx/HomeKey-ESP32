// Build: c++ -std=c++20 -Wall -Wextra -I../main/include origin_test.cpp -o origin_test && ./origin_test
#include "SameOrigin.hpp"
#include <cstdio>
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main() {
  CHECK(isSameOrigin("", "10.0.0.5"));                                // curl
  CHECK(isSameOrigin("http://10.0.0.5", "10.0.0.5"));
  CHECK(isSameOrigin("https://10.0.0.5:8443", "10.0.0.5:8443"));
  CHECK(isSameOrigin("http://HK-Lock.local", "hk-lock.local"));
  CHECK(!isSameOrigin("http://evil.example", "10.0.0.5"));
  CHECK(!isSameOrigin("http://10.0.0.5.evil.example", "10.0.0.5"));
  CHECK(!isSameOrigin("http://10.0.0.50", "10.0.0.5"));
  CHECK(!isSameOrigin("http://10.0.0.5:81", "10.0.0.5"));
  CHECK(!isSameOrigin("null", "10.0.0.5"));                           // sandboxed page
  CHECK(!isSameOrigin("http://", ""));
  CHECK(!isSameOrigin("ftp://10.0.0.5", "10.0.0.5"));
  std::puts(failures ? "FAILED" : "all tests passed");
  return failures != 0;
}
