// Extension messages: data of any extended feature from a server to our clients, in parts that fit a user message.
// Shared by the engine and the csextended module: standard library only. Nothing here reads a clock.
#pragma once

#include "cse_features.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

namespace cse::messages {

// The user message. Its size must be registered as variable.
inline constexpr char kUserMessage[] = "CseExt";
// The command with which a client reports the versions it uses, as a policy without required features.
inline constexpr char kCapsCommand[] = "csecaps";

// A part begins with its kind, one byte. All numbers are little-endian.
enum class Kind : std::uint8_t {
    Reserved = 0,
    Data = 1,
    // Forget everything kept. Nothing follows.
    ForgetKept = 2
};

// The second byte of a data part. A part with other bits is dropped.
inline constexpr std::uint8_t kFirstFlag = 1;
inline constexpr std::uint8_t kLastFlag = 2;
// Only the first part needs it. Later parts may have it.
inline constexpr std::uint8_t kKeptFlag = 4;

// GoldSrc limits user messages of variable size to this.
inline constexpr std::size_t kMaxPartBytes = 192;
// What the engine adds to each part: the number of the user message and its size.
inline constexpr std::size_t kEngineHeaderBytes = 2;
inline constexpr std::size_t kMaxPartBytesOnWire = kMaxPartBytes + kEngineHeaderBytes;
// Kind, flags, number, feature, version, slot, and the bytes of data in all parts as 32 bits.
inline constexpr std::size_t kFirstHeaderBytes = 10;
// Kind, flags, number, and the position of the part as 16 bits, starting at 1.
inline constexpr std::size_t kLaterHeaderBytes = 5;

// The number groups the parts of a message. HLTV and demos add their own messages to the server's.
inline constexpr unsigned kServerNumbers = 128;
inline constexpr unsigned kFirstReplayNumber = kServerNumbers;

inline constexpr int kMaxFeature = 255;
// What a receiver accepts in one message.
inline constexpr std::size_t kMaxMessageBytes = 65536;
// What a server sends in one message. More would take a joining player's whole rate for seconds.
inline constexpr std::size_t kMaxSentBytes = 16384;
inline constexpr std::size_t kMaxUnfinishedMessages = 4;

// Added to the data of each message when the memory of stores and queues is counted.
inline constexpr std::size_t kEntryCost = 32;
// What a server and a client keep, with the cost of each entry.
inline constexpr std::size_t kMaxKeptSentBytes = 16384;
inline constexpr std::size_t kMaxKeptBytes = 65536;
inline constexpr std::size_t kMaxKeptEntries = 1024;
// What a receiver may hold while slots change faster than their messages arrive. With room beyond what a server keeps,
// most messages can go in their order.
inline constexpr std::size_t kMaxHeldBytes = 2 * kMaxKeptSentBytes;
// The ordinary messages that wait for one receiver, with the cost of each entry.
inline constexpr std::size_t kMaxQueuedBytes = 2 * kMaxSentBytes;

// A client can keep everything that SendQueue lets it hold.
static_assert(kMaxHeldBytes <= kMaxKeptBytes && kMaxHeldBytes / kEntryCost <= kMaxKeptEntries);

struct Message {
    std::uint8_t feature = 0;
    std::uint8_t version = 0;
    // Only for kept messages, otherwise 0.
    std::uint8_t slot = 0;
    // The last kept message of each slot is the state of the feature, also for receivers that come later.
    bool kept = false;
    std::vector<std::uint8_t> data;

    // An empty kept message removes what its slot holds.
    bool Removes() const { return kept && data.empty(); }
};

// Stores and queues share a message and never change it.
using SharedMessage = std::shared_ptr<const Message>;

SharedMessage Share(Message message);

// Whether the format can carry this message.
bool IsValid(const Message& message);

// Whether it is also small enough for a server to send.
bool CanSend(const Message& message);

// Whether a receiver that uses these versions wants the message. Only the same version counts.
bool IsUsed(const Message& message, const features::Policy& used);

struct Part {
    std::array<std::uint8_t, kMaxPartBytes> bytes{};
    std::size_t size = 0;

    std::size_t BytesOnWire() const { return size + kEngineHeaderBytes; }
};

Part ForgetKeptPart();

// Writes the parts of one message, one after another. Has no parts when the message is null or not valid.
class PartWriter {
public:
    PartWriter() = default;
    PartWriter(SharedMessage message, std::uint8_t number);

    bool Done() const { return message_ == nullptr; }
    // Null when done.
    const SharedMessage& Current() const { return message_; }
    std::uint8_t Number() const { return number_; }
    // The size of the next part, or 0 when done.
    std::size_t NextPartBytes() const;
    // An empty part when done. Lets go of the message with its last part.
    Part Next();

private:
    std::size_t HeaderBytes() const { return index_ == 0 ? kFirstHeaderBytes : kLaterHeaderBytes; }

    SharedMessage message_;
    std::size_t written_ = 0;
    std::uint16_t index_ = 0;
    std::uint8_t number_ = 0;
};

enum class Received {
    // The part was skipped or dropped, or its message is not complete yet.
    Nothing,
    Message,
    // The receiver clears its store. Messages in progress are newer than that and go on.
    ForgetKept
};

// Puts received parts together. Accepts any bytes.
class Assembler {
public:
    // Reads the content of one user message. Takes only messages that IsUsed accepts, and decides that before it stores
    // anything. Writes the message only when it returns Received::Message.
    Received Receive(const void* data, std::size_t size, const features::Policy& used, Message& message);
    // For a new connection, map or place in a demo.
    void Clear() { unfinished_.clear(); }
    std::size_t Unfinished() const { return unfinished_.size(); }

private:
    struct InProgress {
        std::uint8_t number = 0;
        unsigned nextIndex = 1;
        std::size_t total = 0;
        Message message;
    };

    Received ReceiveFirst(const std::uint8_t* data, std::size_t size, const features::Policy& used, Message& message);
    Received ReceiveLater(const std::uint8_t* data, std::size_t size, Message& message);
    std::vector<InProgress>::iterator Find(std::uint8_t number);
    void Drop(std::uint8_t number);

    // The one that has waited longest for its next part comes first.
    std::vector<InProgress> unfinished_;
};

// Version is part of it, because clients on one map can use different versions of a feature.
struct KeptKey {
    std::uint8_t feature;
    std::uint8_t version;
    std::uint8_t slot;

    friend bool operator==(const KeptKey& left, const KeptKey& right) {
        return left.feature == right.feature && left.version == right.version && left.slot == right.slot;
    }
    friend bool operator<(const KeptKey& left, const KeptKey& right) {
        return std::tie(left.feature, left.version, left.slot) < std::tie(right.feature, right.version, right.slot);
    }
};

KeptKey KeyOf(const Message& message);

// The last kept message of each slot.
class KeptStore {
public:
    using Map = std::map<KeptKey, SharedMessage>;

    explicit KeptStore(std::size_t maxBytes, std::size_t maxEntries = kMaxKeptEntries)
        : maxBytes_(maxBytes), maxEntries_(maxEntries) {}

    // Replaces what the slot holds. An empty message removes it, which always works. Returns false and changes nothing
    // when the message is null, not valid or not kept, or does not fit. A client should then remove the slot, because
    // what it holds is out of date.
    bool Put(SharedMessage message);
    void Remove(const KeptKey& key);
    // Removes every message for which the function returns true.
    template <typename Predicate>
    void RemoveIf(Predicate remove);
    void Clear();

    // Null when the slot holds nothing.
    SharedMessage Find(const KeptKey& key) const;
    // In the order of their keys.
    const Map& Messages() const { return messages_; }
    // With the cost of each entry.
    std::size_t Bytes() const { return bytes_; }

private:
    std::size_t maxBytes_;
    std::size_t maxEntries_;
    std::size_t bytes_ = 0;
    Map messages_;
};

template <typename Predicate>
void KeptStore::RemoveIf(Predicate remove) {
    for (auto entry = messages_.begin(); entry != messages_.end();) {
        if (remove(*entry->second)) {
            bytes_ -= entry->second->data.size() + kEntryCost;
            entry = messages_.erase(entry);
        } else {
            ++entry;
        }
    }
}

// What one receiver still has to get. Sends one message after another, in the order in which they were added. A kept
// message takes the place of an older one for its slot that still waits. If the receiver would otherwise hold more than
// kMaxHeldBytes, messages that empty a slot or make it smaller go first.
class SendQueue {
public:
    explicit SendQueue(std::size_t maxBytes = kMaxQueuedBytes) : maxBytes_(maxBytes) {}

    // Returns false when the message is null or a server may not send it, or when an ordinary message does not fit.
    // Kept messages do not count toward the limit: only one waits for each slot, and a lost one would leave the
    // receiver with the wrong state. The caller checks that the receiver uses the version.
    bool Add(SharedMessage message);
    // Adds what the store holds for a receiver that uses these versions.
    void AddKept(const KeptStore& store, const features::Policy& used);
    // Writes the next part. Returns false when nothing waits or Part::BytesOnWire() would be more than the room.
    bool Next(std::size_t room, Part& part);
    // For a receiver that starts again: a new connection or map.
    void Clear();

    bool Empty() const { return writer_.Done() && waiting_.empty(); }
    // The ordinary messages that wait or are half sent, with the cost of each entry.
    std::size_t Bytes() const { return bytes_; }

private:
    void AddKeptMessage(SharedMessage message);
    std::deque<SharedMessage>::iterator NextWaiting();
    // What the receiver holds in this slot.
    std::size_t HeldBytes(const KeptKey& key) const;
    void SetHeldBytes(const KeptKey& key, std::size_t bytes);

    std::size_t maxBytes_;
    std::size_t bytes_ = 0;
    unsigned nextNumber_ = 0;
    PartWriter writer_;
    std::deque<SharedMessage> waiting_;
    // The slots that the receiver holds, or holds in part, with the cost of each.
    std::map<KeptKey, std::size_t> held_;
    std::size_t allHeldBytes_ = 0;
};

// Limits how fast one receiver gets extension messages, so that game updates keep most of its rate.
class Pace {
public:
    static constexpr double kMaxBytesPerSecond = 8192.0;
    static constexpr double kShareOfRate = 0.25;
    // The lowest rate that servers give a player. A lower or unknown rate, such as 0, counts as this.
    static constexpr double kMinRate = 1000.0;
    // How long a receiver can save up what it did not use. It can always save up one full part.
    static constexpr double kBurstSeconds = 0.125;

    // The bytes that may go out now. Time is in seconds from any fixed point, the rate in bytes a second. A clock that
    // jumps back adds nothing, and one that jumps ahead adds no more than a burst.
    std::size_t Room(double now, double rate);
    // Takes Part::BytesOnWire() of each part that was sent. Spending more than the room is made up for later.
    void Spend(std::size_t bytes) { room_ -= static_cast<double>(bytes); }
    void Reset() { *this = {}; }

private:
    bool started_ = false;
    double last_ = 0.0;
    double room_ = 0.0;
};

} // namespace cse::messages
