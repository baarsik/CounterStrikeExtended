#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "ExtendedStatsReplay.h"
#include "cse_extended_stats_protocol.h"

using cse::demoplayer::ExtendedStatsReplay;

namespace {

constexpr int HealthId = 70;
constexpr int ArmorId = 71;
constexpr int FixedOtherId = 72;
constexpr int VariableOtherId = 73;
constexpr int UnregisteredId = 99;
constexpr int FixedOtherBytes = 3;
constexpr int MaxClients = 4;

int MessageSize(int message) {
    switch (message) {
    case HealthId:
    case ArmorId:
        return static_cast<int>(ExtendedStatsReplay::PayloadBytes);
    case FixedOtherId:
        return FixedOtherBytes;
    case VariableOtherId:
        return ExtendedStatsReplay::VariableSize;
    default:
        return ExtendedStatsReplay::UnknownSize;
    }
}

void AddStat(std::vector<unsigned char>& frame, int message, int player, std::int32_t amount) {
    frame.push_back(static_cast<unsigned char>(message));
    frame.push_back(static_cast<unsigned char>(player));
    constexpr int ByteBits = 8;
    constexpr int AmountBits = 32;
    constexpr std::uint32_t ByteMask = 0xff;
    const auto bits = static_cast<std::uint32_t>(amount);
    for (int shift = 0; shift < AmountBits; shift += ByteBits) {
        frame.push_back(static_cast<unsigned char>((bits >> shift) & ByteMask));
    }
}

struct Written {
    int message;
    int player;
    std::int32_t amount;
};

std::vector<Written> WriteAll(const ExtendedStatsReplay& replay) {
    std::vector<Written> written;
    replay.Write([&written](int message, const unsigned char* payload) {
        int player = 0;
        std::int32_t amount = 0;
        if (!cse::extstats::DecodeMessage(payload, ExtendedStatsReplay::PayloadBytes, MaxClients, player, amount)) {
            player = -1;
        }
        written.push_back({message, player, amount});
    });
    return written;
}

bool Find(const std::vector<Written>& written, int message, int player, std::int32_t amount) {
    for (const Written& item : written) {
        if (item.message == message && item.player == player) {
            return item.amount == amount;
        }
    }
    return false;
}

int failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

bool Add(ExtendedStatsReplay& replay, const std::vector<unsigned char>& frame) {
    return replay.AddFrame(frame.data(), frame.size(), MessageSize);
}

} // namespace

int main(int argc, char** argv) {
    const char* scenario = argc > 1 ? argv[1] : "";
    if (std::strcmp(scenario, "newest") == 0) {
        ExtendedStatsReplay replay(HealthId, ArmorId, MaxClients);
        std::vector<unsigned char> newer;
        AddStat(newer, HealthId, 1, 40);
        AddStat(newer, HealthId, 1, 35);
        std::vector<unsigned char> older;
        AddStat(older, HealthId, 1, 100);
        AddStat(older, HealthId, 2, 77);
        AddStat(older, ArmorId, 2, 50);
        Check(Add(replay, newer) && Add(replay, older), "well-formed frames are accepted");
        const std::vector<Written> written = WriteAll(replay);
        Check(Find(written, HealthId, 1, 35), "last message of the newest frame wins");
        Check(Find(written, HealthId, 2, 77), "older frame fills a player the newer frame lacks");
        Check(Find(written, ArmorId, 2, 50), "armor is replayed under its own message");
        Check(written.size() == static_cast<std::size_t>(2 * MaxClients), "every player of each stat is written");
    } else if (std::strcmp(scenario, "unknown") == 0) {
        ExtendedStatsReplay replay(HealthId, ArmorId, MaxClients);
        Check(Find(WriteAll(replay), HealthId, 3, cse::extstats::InvalidAmount),
              "a player without recorded values is invalidated");
        Check(Find(WriteAll(replay), ArmorId, 3, cse::extstats::InvalidAmount),
              "missing armor is invalidated");
        ExtendedStatsReplay healthOnly(HealthId, 0, MaxClients);
        const std::vector<Written> written = WriteAll(healthOnly);
        Check(written.size() == static_cast<std::size_t>(MaxClients), "an unregistered stat is never written");
        Check(!ExtendedStatsReplay(0, 0, MaxClients).Enabled(), "a demo without the messages is not replayed");
    } else if (std::strcmp(scenario, "parsing") == 0) {
        ExtendedStatsReplay replay(HealthId, ArmorId, MaxClients);
        std::vector<unsigned char> frame = {FixedOtherId, 1, 2, 3, VariableOtherId, 2, HealthId, 9};
        AddStat(frame, HealthId, 4, 64);
        frame.push_back(FixedOtherId);
        frame.insert(frame.end(), {0, 0, 0});
        Check(Add(replay, frame), "fixed and length-prefixed messages are skipped");
        Check(Find(WriteAll(replay), HealthId, 4, 64), "a stat after other messages is found");

        ExtendedStatsReplay broken(HealthId, ArmorId, MaxClients);
        std::vector<unsigned char> bad;
        AddStat(bad, HealthId, 1, 10);
        bad.push_back(UnregisteredId);
        Check(!Add(broken, bad), "an unregistered message rejects the frame");
        Check(Find(WriteAll(broken), HealthId, 1, cse::extstats::InvalidAmount), "a rejected frame adds nothing");
        std::vector<unsigned char> truncated;
        AddStat(truncated, HealthId, 1, 10);
        truncated.pop_back();
        Check(!Add(broken, truncated), "a truncated payload rejects the frame");
        const std::vector<unsigned char> missingLength = {VariableOtherId};
        Check(!Add(broken, missingLength), "a missing length byte rejects the frame");
        std::vector<unsigned char> later;
        AddStat(later, HealthId, 1, 10);
        Check(Add(broken, later), "a later well-formed frame is still accepted");
        Check(Find(WriteAll(broken), HealthId, 1, 10), "values after a rejected frame are kept");
        Check(broken.AddFrame(nullptr, 0, MessageSize), "a frame without user messages is accepted");
    } else if (std::strcmp(scenario, "bounds") == 0) {
        ExtendedStatsReplay replay(HealthId, ArmorId, MaxClients);
        std::vector<unsigned char> frame;
        AddStat(frame, HealthId, 0, 10);
        AddStat(frame, HealthId, MaxClients + 1, 10);
        AddStat(frame, HealthId, 1, 0x05040302);
        Check(Add(replay, frame), "out-of-range subjects parse");
        Check(!replay.Complete() && Find(WriteAll(replay), HealthId, 1, 0x05040302),
              "only in-range subjects are recorded");
        Check(WriteAll(replay).size() == static_cast<std::size_t>(2 * MaxClients), "no out-of-range player is written");
        ExtendedStatsReplay wide(HealthId, 0, ExtendedStatsReplay::MaximumPlayer + 1);
        int lastPlayer = 0;
        int writes = 0;
        wide.Write([&lastPlayer, &writes](int, const unsigned char* payload) {
            lastPlayer = payload[0];
            ++writes;
        });
        Check(writes == ExtendedStatsReplay::MaximumPlayer && lastPlayer == ExtendedStatsReplay::MaximumPlayer,
              "players past the subject byte are never written");
    } else if (std::strcmp(scenario, "complete") == 0) {
        ExtendedStatsReplay replay(HealthId, ArmorId, MaxClients);
        std::vector<unsigned char> frame;
        for (int player = 1; player <= MaxClients; ++player) {
            AddStat(frame, HealthId, player, player);
            AddStat(frame, ArmorId, player, player);
        }
        Check(replay.Enabled() && !replay.Complete(), "a fresh replay needs values");
        Check(Add(replay, frame) && replay.Complete(), "a full snapshot completes the replay");
        Check(replay.Enabled(), "a completed replay still writes its values");
        Check(replay.MaximumBytes() == static_cast<std::size_t>(2 * MaxClients) *
                                           ExtendedStatsReplay::MaximumMessageBytes,
              "the byte bound covers every written message");
    } else {
        std::fputs("FAIL: unknown scenario\n", stderr);
        return 1;
    }
    return failures == 0 ? 0 : 1;
}
