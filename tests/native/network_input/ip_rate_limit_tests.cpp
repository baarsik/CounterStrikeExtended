// Complete src/engine/ipratelimit.cpp with a controlled clock.
#include "check.h"

#include "cvar.h"
#include "ipratelimit.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <memory>

cvar_t max_queries_sec = {"max_queries_sec", "3", 0, 3.0f, nullptr};
cvar_t max_queries_sec_global = {"max_queries_sec_global", "30", 0, 30.0f, nullptr};
cvar_t max_queries_window = {"max_queries_window", "60", 0, 60.0f, nullptr};

namespace {

std::time_t now = 1700000000;

std::time_t FixtureTime() {
    return now;
}

} // namespace

// The source reads the clock through this macro. Every header it uses is included above.
#define time(output) FixtureTime()
#include "ipratelimit.cpp"
#undef time

namespace {

constexpr int ExpireSeconds = 120;

netadr_t Address(std::uint32_t host) {
    netadr_t address{};
    address.type = NA_IP;
    std::memcpy(address.ip, &host, sizeof(host));
    return address;
}

std::uint32_t Spread(std::uint32_t index) {
    return index * 2654435761u;
}

// The tree is full of fresh entries around a few expired ones. The sweep must stop at its first node.
void TestExpiredEntries() {
    for (const std::uint32_t expired : {0u, 1u, 5u, 300u, 600u}) {
        for (const std::uint32_t fresh : {400u, 505u, 520u, 700u}) {
            const auto limiter = std::make_unique<CIPRateLimit>();
            for (std::uint32_t index = 0; index < expired; ++index) {
                limiter->CheckIP(Address(Spread(index)));
            }
            now += ExpireSeconds + 1;
            for (std::uint32_t index = 0; index < fresh; ++index) {
                limiter->CheckIP(Address(Spread(1000 + index)));
            }
            ++now;
            limiter->CheckIP(Address(Spread(5000)));
        }
    }
}

void TestPerAddressLimit() {
    const auto limiter = std::make_unique<CIPRateLimit>();
    max_queries_sec_global.value = 1e9f;
    const int allowed = static_cast<int>(max_queries_sec.value * max_queries_window.value);
    for (int packet = 0; packet < allowed; ++packet) {
        CHECK(limiter->CheckIP(Address(1)));
    }
    CHECK(!limiter->CheckIP(Address(1)));
    CHECK(limiter->CheckIP(Address(2)));
    now += static_cast<int>(max_queries_window.value) + 1;
    CHECK(limiter->CheckIP(Address(1)));
}

void TestManyAddresses() {
    constexpr std::uint32_t Addresses = 300000;
    constexpr std::uint32_t PacketsPerSecond = 50000;
    const auto limiter = std::make_unique<CIPRateLimit>();
    max_queries_sec_global.value = 1e9f;
    const auto start = std::chrono::steady_clock::now();
    for (std::uint32_t index = 0; index < Addresses; ++index) {
        CHECK(limiter->CheckIP(Address(Spread(index))));
        now += index % PacketsPerSecond == 0;
    }
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    // Far above the expected time, and far below that of a walk over every known address for each packet.
    CHECK(elapsed.count() < 20.0);

    // The global limit still counts sources that find the table full.
    now += static_cast<int>(max_queries_window.value) + 1;
    max_queries_sec_global.value = 1.0f;
    int accepted = 0;
    for (std::uint32_t index = 0; index < 1000; ++index) {
        accepted += limiter->CheckIP(Address(Spread(Addresses + index)));
    }
    CHECK(accepted == static_cast<int>(max_queries_window.value));
}

} // namespace

int main() {
    TestExpiredEntries();
    TestPerAddressLimit();
    TestManyAddresses();
    std::printf("IP rate limit passed\n");
    return 0;
}
