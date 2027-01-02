// Reads any bytes as steps of a server with one player: messages, kept messages, time that passes and a new connection.
// In the end the player must hold what the server keeps, and must have every ordinary message in order.
#include "cse_messages.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <utility>

namespace {
using namespace cse::messages;

constexpr std::size_t StepBytes = 4;
constexpr std::size_t MaximumSteps = 2000;
constexpr unsigned FeatureCount = 3;
constexpr unsigned SlotCount = 4;

void Require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

struct Server {
    const cse::features::Policy used{1, {{1, false}, {2, false}}};
    KeptStore kept{kMaxKeptSentBytes};
    SendQueue queue;
    Pace pace;
    double now = 0.0;
    std::deque<SharedMessage> ordinary;
    // The player.
    Assembler assembler;
    // With the server's limit: at no time may old data make the player hold more than the server keeps.
    KeptStore received{kMaxKeptSentBytes};

    bool Send(std::size_t room) {
        Part part;
        if (!queue.Next(room, part)) {
            return false;
        }
        Require(part.size > 0 && part.BytesOnWire() <= room);
        pace.Spend(part.BytesOnWire());
        Message message;
        if (assembler.Receive(part.bytes.data(), part.size, used, message) == Received::Message) {
            if (message.kept) {
                Require(received.Put(Share(std::move(message))));
            } else {
                Require(!ordinary.empty() && ordinary.front()->data == message.data);
                ordinary.pop_front();
            }
        }
        // The server sends one message after another.
        Require(assembler.Unfinished() <= 1);
        return true;
    }

    void Join() {
        queue.Clear();
        assembler.Clear();
        received.Clear();
        ordinary.clear();
        pace.Reset();
        queue.AddKept(kept, used);
    }

    void Add(Message message) {
        const SharedMessage shared = Share(std::move(message));
        if (shared->kept && !kept.Put(shared)) {
            return;
        }
        if (IsUsed(*shared, used) && queue.Add(shared) && !shared->kept) {
            ordinary.push_back(shared);
        }
        Require(queue.Bytes() <= kMaxQueuedBytes && kept.Bytes() <= kMaxKeptSentBytes);
    }

    void RequireSameState() {
        while (Send(kMaxPartBytesOnWire)) {
        }
        Require(queue.Empty() && queue.Bytes() == 0 && ordinary.empty() && assembler.Unfinished() == 0);
        std::size_t count = 0;
        for (const auto& [key, message] : kept.Messages()) {
            if (IsUsed(*message, used)) {
                const SharedMessage copy = received.Find(key);
                Require(copy != nullptr && copy->data == message->data);
                ++count;
            }
        }
        Require(received.Messages().size() == count);
    }
};
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    enum Step { Ordinary, Keep, Remove, Wait, SendParts, NewConnection, StepCount };
    Server server;
    const std::size_t steps = std::min(size / StepBytes, MaximumSteps);
    for (std::size_t i = 0; i < steps; ++i, data += StepBytes) {
        const unsigned value = data[2] | static_cast<unsigned>(data[3]) << 8;
        Message message;
        message.feature = static_cast<std::uint8_t>(1 + data[1] % FeatureCount);
        message.version = static_cast<std::uint8_t>(1 + data[1] / FeatureCount % 2);
        switch (data[0] % StepCount) {
        case Keep:
        case Remove:
            message.kept = true;
            message.slot = static_cast<std::uint8_t>(data[1] / (2 * FeatureCount) % SlotCount);
            [[fallthrough]];
        case Ordinary:
            if (data[0] % StepCount != Remove) {
                message.data.assign(value % (kMaxSentBytes + 2), static_cast<std::uint8_t>(i));
            }
            server.Add(std::move(message));
            break;
        case Wait: {
            // Any time and rate, also going back and values that are not numbers.
            float change = 0.0f;
            std::memcpy(&change, data, sizeof(change));
            server.now = data[1] % 2 == 0 ? server.now + value / 1000.0 : static_cast<double>(change);
            const std::size_t room = server.pace.Room(server.now, static_cast<double>(change));
            Require(room <= static_cast<std::size_t>(Pace::kMaxBytesPerSecond * Pace::kBurstSeconds));
            server.Send(room);
            break;
        }
        case SendParts:
            for (unsigned part = data[1]; part > 0 && server.Send(value); --part) {
            }
            break;
        default:
            server.Join();
            break;
        }
    }
    server.RequireSameState();
    return 0;
}
