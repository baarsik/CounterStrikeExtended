#ifndef DEMOPLAYER_EXTENDED_STATS_REPLAY_H
#define DEMOPLAYER_EXTENDED_STATS_REPLAY_H

#include <cstddef>
#include <cstring>
#include <vector>

namespace cse {
namespace demoplayer {

// Finds the newest recorded HealthEx and BatteryEx payload for every player before a seek target. Frames are
// visited newest first; a backward seek writes the result so the client holds the values it would have after
// playing up to the target instead of values from later in the demo. The payload layout mirrors
// public/cse_extended_stats_protocol.h, which this C++14 module cannot include.
class ExtendedStatsReplay {
  public:
    // A subject byte followed by a little-endian 32-bit amount.
    static constexpr std::size_t PayloadBytes = 5;
    // A registered size of -1 prefixes each message with a length byte.
    static constexpr int VariableSize = -1;
    // Returned by the size lookup for a message number the world never registered.
    static constexpr int UnknownSize = -2;
    static constexpr int StatCount = 2;
    // The payload names its player in one byte.
    static constexpr int MaximumPlayer = 255;

    // A message number of zero means the demo never registered that message.
    ExtendedStatsReplay(int healthMessage, int armorMessage, int maxClients)
        : messages_{healthMessage, armorMessage},
          maxClients_(maxClients < 0 ? 0 : (maxClients > MaximumPlayer ? MaximumPlayer : maxClients)) {
        for (int stat = 0; stat < StatCount; ++stat) {
            if (messages_[stat] != 0) {
                remaining_ += maxClients_;
            }
        }
        entries_.resize(static_cast<std::size_t>(StatCount) * static_cast<std::size_t>(maxClients_ + 1));
    }

    // False when the demo registered neither message, so there is nothing to replay.
    bool Enabled() const {
        return maxClients_ > 0 && (messages_[0] != 0 || messages_[1] != 0);
    }

    bool Complete() const {
        return remaining_ == 0;
    }

    // Adds one frame's stored user messages. Inside a frame the last message for a player wins; a value already
    // taken from a newer frame is kept. A buffer that cannot be parsed adds nothing and returns false.
    template <typename MessageSize>
    bool AddFrame(const unsigned char* data, std::size_t size, MessageSize messageSize) {
        if (data == nullptr) {
            return size == 0;
        }
        found_.clear();
        std::size_t offset = 0;
        while (offset < size) {
            const int message = data[offset];
            ++offset;
            int length = messageSize(message);
            if (length == VariableSize) {
                if (offset >= size) {
                    return false;
                }
                length = data[offset];
                ++offset;
            }
            if (length < 0 || static_cast<std::size_t>(length) > size - offset) {
                return false;
            }
            const int stat = StatOf(message);
            if (stat >= 0 && static_cast<std::size_t>(length) == PayloadBytes) {
                const int player = data[offset];
                if (player >= 1 && player <= maxClients_) {
                    found_.push_back({Index(stat, player), offset});
                }
            }
            offset += static_cast<std::size_t>(length);
        }
        for (auto item = found_.rbegin(); item != found_.rend(); ++item) {
            Entry& entry = entries_[item->entry];
            if (!entry.found) {
                entry.found = true;
                std::memcpy(entry.payload, data + item->offset, PayloadBytes);
                --remaining_;
            }
        }
        return true;
    }

    // Calls write(message, payload) for every player of each registered stat, health first. A player without a
    // recorded value gets the protocol's invalid amount, which is the client state before the first message.
    template <typename Writer>
    void Write(Writer write) const {
        for (int stat = 0; stat < StatCount; ++stat) {
            if (messages_[stat] == 0) {
                continue;
            }
            for (int player = 1; player <= maxClients_; ++player) {
                const Entry& entry = entries_[Index(stat, player)];
                if (entry.found) {
                    write(messages_[stat], entry.payload);
                } else {
                    // Amount -1 (InvalidAmount) in little-endian order after the subject byte.
                    const unsigned char invalid[PayloadBytes] = {static_cast<unsigned char>(player), 0xff, 0xff,
                                                                 0xff, 0xff};
                    write(messages_[stat], invalid);
                }
            }
        }
    }

    // The most bytes Write can produce for one stat value, including the message number and a length byte.
    static constexpr std::size_t MaximumMessageBytes = PayloadBytes + 2;

    std::size_t MaximumBytes() const {
        return static_cast<std::size_t>(StatCount) * static_cast<std::size_t>(maxClients_) * MaximumMessageBytes;
    }

  private:
    struct Entry {
        bool found = false;
        unsigned char payload[PayloadBytes] = {};
    };

    // A stat message inside the frame being added: its slot and the offset of its payload.
    struct Found {
        std::size_t entry;
        std::size_t offset;
    };

    int StatOf(int message) const {
        for (int stat = 0; stat < StatCount; ++stat) {
            if (messages_[stat] != 0 && messages_[stat] == message) {
                return stat;
            }
        }
        return -1;
    }

    std::size_t Index(int stat, int player) const {
        return static_cast<std::size_t>(stat) * static_cast<std::size_t>(maxClients_ + 1) +
               static_cast<std::size_t>(player);
    }

    int messages_[StatCount];
    int maxClients_;
    int remaining_ = 0;
    std::vector<Entry> entries_;
    // Reused by every AddFrame call, since a seek can visit every frame of the demo.
    std::vector<Found> found_;
};

} // namespace demoplayer
} // namespace cse

#endif
