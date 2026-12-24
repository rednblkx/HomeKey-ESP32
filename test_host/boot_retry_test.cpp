// c++ -std=c++20 -I../main/include boot_retry_test.cpp -o boot_retry_test && ./boot_retry_test
#include "BootRetry.hpp"
#include <cstdio>
#include <initializer_list>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main() {
    for (uint32_t garbage : {0u, 1u, 2u, 3u, 0xDEADBEEFu, 0xFFFFFFFFu}) {   // after a power cut
        BootRetry r{garbage, 0x12345678u};
        CHECK(r.failed()); CHECK(r.failed());
        CHECK(!r.failed()); CHECK(!r.failed());     // stays in the setup Wi-Fi, no restart loop
        r.succeeded();
        CHECK(r.failed()); CHECK(r.failed()); CHECK(!r.failed());
    }
    BootRetry ok{5u, ~5u};                          // valid check value, impossible count
    CHECK(ok.failed()); CHECK(ok.failed()); CHECK(!ok.failed());
    if (!fails) std::puts("all tests passed");
    return fails != 0;
}
