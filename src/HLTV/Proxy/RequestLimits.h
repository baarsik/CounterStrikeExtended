#ifndef REQUESTLIMITS_H
#define REQUESTLIMITS_H

#include "HLTV/common/NetAddress.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <random>

inline std::uint32_t AddressKey(const NetAddress& address) {
    static_assert(sizeof(address.m_IP) == sizeof(std::uint32_t), "an address is four bytes");
    std::uint32_t key;
    std::memcpy(&key, address.m_IP, sizeof(key));
    return key;
}

// Limits replies that are larger than their request, so a forged source receives little.
class ReplyLimiter {
public:
    bool Allow(const NetAddress& address, double now) {
        if (now >= windowEnd || now < windowEnd - WindowSeconds) {
            counts.fill(0);
            windowEnd = now + WindowSeconds;
        }

        unsigned char& count = counts[Slot(AddressKey(address))];
        if (count >= RepliesPerWindow) {
            return false;
        }
        ++count;
        return true;
    }

private:
    static constexpr double WindowSeconds = 1.0;
    // Leaves room for several server browsers behind one address.
    static constexpr unsigned char RepliesPerWindow = 10;
    static constexpr std::size_t Slots = 4096;

    // The salt keeps an outsider from choosing addresses that share someone else's slot.
    std::size_t Slot(std::uint32_t key) const {
        std::uint64_t hash = (static_cast<std::uint64_t>(salt[0]) << 32 | salt[1]) ^ key;
        hash = (hash ^ hash >> 33) * 0xff51afd7ed558ccdULL;
        hash = (hash ^ hash >> 33) * 0xc4ceb9fe1a85ec53ULL;
        return static_cast<std::size_t>((hash ^ hash >> 33) % Slots);
    }

    std::array<unsigned char, Slots> counts{};
    std::array<std::uint32_t, 2> salt{std::random_device{}(), std::random_device{}()};
    double windowEnd = 0.0;
};

// Refuses the admin password for a while after repeated wrong guesses from one address.
class PasswordGuard {
public:
    bool IsBlocked(const NetAddress& address, double now) {
        const Entry* entry = Find(AddressKey(address), now);
        return entry != nullptr && entry->failures >= MaximumFailures;
    }

    void AddFailure(const NetAddress& address, double now) {
        const std::uint32_t key = AddressKey(address);
        Entry* entry = Find(key, now);
        if (entry == nullptr) {
            entry = &entries[0];
            for (Entry& candidate : entries) {
                if (candidate.failures < entry->failures
                    || (candidate.failures == entry->failures && candidate.lastFailure < entry->lastFailure)) {
                    entry = &candidate;
                }
            }
            *entry = Entry{};
            entry->key = key;
        }
        ++entry->failures;
        entry->lastFailure = now;
    }

    void Clear(const NetAddress& address, double now) {
        Entry* entry = Find(AddressKey(address), now);
        if (entry != nullptr) {
            *entry = Entry{};
        }
    }

private:
    static constexpr int MaximumFailures = 10;
    static constexpr double ForgetSeconds = 60.0;
    static constexpr std::size_t MaximumAddresses = 64;

    struct Entry {
        std::uint32_t key = 0;
        int failures = 0;
        double lastFailure = 0.0;
    };

    Entry* Find(std::uint32_t key, double now) {
        Entry* found = nullptr;
        for (Entry& entry : entries) {
            if (entry.failures > 0 && now - entry.lastFailure >= ForgetSeconds) {
                entry = Entry{};
            }
            if (entry.failures > 0 && entry.key == key) {
                found = &entry;
            }
        }
        return found;
    }

    std::array<Entry, MaximumAddresses> entries{};
};

#endif
