#include "cse_messages.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace cse::messages {
namespace {
constexpr std::uint8_t kKnownFlags = kFirstFlag | kLastFlag | kKeptFlag;
constexpr unsigned kByteBits = 8;
constexpr std::uint32_t kByteMask = 0xff;

// Where the fields of a data part are.
constexpr std::size_t kFlagsOffset = 1;
constexpr std::size_t kNumberOffset = 2;
constexpr std::size_t kNumberEnd = kNumberOffset + 1;
constexpr std::size_t kFeatureOffset = 3;
constexpr std::size_t kVersionOffset = 4;
constexpr std::size_t kSlotOffset = 5;
constexpr std::size_t kTotalOffset = 6;
constexpr std::size_t kIndexOffset = 3;
static_assert(kTotalOffset + sizeof(std::uint32_t) == kFirstHeaderBytes);
static_assert(kIndexOffset + sizeof(std::uint16_t) == kLaterHeaderBytes);
// The parts of the largest message can be counted in 16 bits.
static_assert(kMaxMessageBytes / (kMaxPartBytes - kLaterHeaderBytes) < UINT16_MAX);

void WriteNumber(std::uint8_t* target, std::uint32_t value, std::size_t bytes) {
    for (std::size_t i = 0; i < bytes; ++i) {
        target[i] = static_cast<std::uint8_t>((value >> (i * kByteBits)) & kByteMask);
    }
}

std::uint32_t ReadNumber(const std::uint8_t* source, std::size_t bytes) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < bytes; ++i) {
        value |= static_cast<std::uint32_t>(source[i]) << (i * kByteBits);
    }
    return value;
}

std::size_t CostOf(const Message& message) {
    return message.data.size() + kEntryCost;
}

// What a slot costs its receiver after this message.
std::size_t SlotCostAfter(const Message& message) {
    return message.Removes() ? 0 : CostOf(message);
}
} // namespace

SharedMessage Share(Message message) {
    return std::make_shared<const Message>(std::move(message));
}

bool IsValid(const Message& message) {
    return message.feature >= 1 && message.version >= 1 && message.version <= features::kMaxVersion &&
           (message.kept || message.slot == 0) && message.data.size() <= kMaxMessageBytes;
}

bool CanSend(const Message& message) {
    return IsValid(message) && message.data.size() <= kMaxSentBytes;
}

bool IsUsed(const Message& message, const features::Policy& used) {
    return message.version >= 1 && features::ChoiceOf(used, message.feature).version == message.version;
}

Part ForgetKeptPart() {
    Part part;
    part.bytes[0] = static_cast<std::uint8_t>(Kind::ForgetKept);
    part.size = 1;
    return part;
}

PartWriter::PartWriter(SharedMessage message, std::uint8_t number) : number_(number) {
    if (message != nullptr && IsValid(*message)) {
        message_ = std::move(message);
    }
}

std::size_t PartWriter::NextPartBytes() const {
    return Done() ? 0 : std::min(HeaderBytes() + message_->data.size() - written_, kMaxPartBytes);
}

Part PartWriter::Next() {
    Part part;
    if (Done()) {
        return part;
    }
    const std::size_t headerBytes = HeaderBytes();
    part.size = NextPartBytes();
    const std::size_t dataBytes = part.size - headerBytes;
    const std::size_t end = written_ + dataBytes;

    std::uint8_t flags = end == message_->data.size() ? kLastFlag : std::uint8_t{0};
    if (index_ == 0) {
        flags |= kFirstFlag;
        if (message_->kept) {
            flags |= kKeptFlag;
        }
        part.bytes[kFeatureOffset] = message_->feature;
        part.bytes[kVersionOffset] = message_->version;
        part.bytes[kSlotOffset] = message_->slot;
        WriteNumber(&part.bytes[kTotalOffset], static_cast<std::uint32_t>(message_->data.size()),
            sizeof(std::uint32_t));
    } else {
        WriteNumber(&part.bytes[kIndexOffset], index_, sizeof(std::uint16_t));
    }
    part.bytes[0] = static_cast<std::uint8_t>(Kind::Data);
    part.bytes[kFlagsOffset] = flags;
    part.bytes[kNumberOffset] = number_;
    std::copy_n(message_->data.data() + written_, dataBytes, part.bytes.data() + headerBytes);

    written_ = end;
    ++index_;
    if ((flags & kLastFlag) != 0) {
        message_.reset();
    }
    return part;
}

Received Assembler::Receive(const void* data, std::size_t size, const features::Policy& used, Message& message) {
    if (data == nullptr || size == 0) {
        return Received::Nothing;
    }
    const std::uint8_t* const bytes = static_cast<const std::uint8_t*>(data);
    if (bytes[0] == static_cast<std::uint8_t>(Kind::ForgetKept)) {
        return size == 1 ? Received::ForgetKept : Received::Nothing;
    }
    if (bytes[0] != static_cast<std::uint8_t>(Kind::Data) || size < kNumberEnd) {
        return Received::Nothing;
    }
    const std::uint8_t flags = bytes[kFlagsOffset];
    if ((flags & kFirstFlag) != 0) {
        // Also when the new message is refused. Its later parts must not end up in the old one.
        Drop(bytes[kNumberOffset]);
    }
    if ((flags & ~kKnownFlags) != 0) {
        return Received::Nothing;
    }
    return (flags & kFirstFlag) != 0 ? ReceiveFirst(bytes, size, used, message) : ReceiveLater(bytes, size, message);
}

Received Assembler::ReceiveFirst(const std::uint8_t* data, std::size_t size, const features::Policy& used,
    Message& message) {
    if (size < kFirstHeaderBytes) {
        return Received::Nothing;
    }
    InProgress started;
    started.number = data[kNumberOffset];
    started.total = ReadNumber(data + kTotalOffset, sizeof(std::uint32_t));
    started.message.feature = data[kFeatureOffset];
    started.message.version = data[kVersionOffset];
    started.message.slot = data[kSlotOffset];
    started.message.kept = (data[kFlagsOffset] & kKeptFlag) != 0;
    const std::size_t dataBytes = size - kFirstHeaderBytes;
    const bool last = (data[kFlagsOffset] & kLastFlag) != 0;
    if (!IsValid(started.message) || !IsUsed(started.message, used) || started.total > kMaxMessageBytes ||
        dataBytes > started.total || (last && dataBytes != started.total)) {
        return Received::Nothing;
    }

    started.message.data.assign(data + kFirstHeaderBytes, data + size);
    if (last) {
        message = std::move(started.message);
        return Received::Message;
    }
    if (unfinished_.size() == kMaxUnfinishedMessages) {
        unfinished_.erase(unfinished_.begin());
    }
    unfinished_.push_back(std::move(started));
    return Received::Nothing;
}

Received Assembler::ReceiveLater(const std::uint8_t* data, std::size_t size, Message& message) {
    const auto found = Find(data[kNumberOffset]);
    if (found == unfinished_.end()) {
        return Received::Nothing;
    }
    std::vector<std::uint8_t>& collected = found->message.data;
    const bool last = (data[kFlagsOffset] & kLastFlag) != 0;
    const std::size_t dataBytes = size < kLaterHeaderBytes ? 0 : size - kLaterHeaderBytes;
    const std::size_t missing = found->total - collected.size();
    if (size < kLaterHeaderBytes || ReadNumber(data + kIndexOffset, sizeof(std::uint16_t)) != found->nextIndex ||
        dataBytes > missing || (last && dataBytes != missing)) {
        unfinished_.erase(found);
        return Received::Nothing;
    }

    // Not insert: MSVC's has an exception handler, which the engine targets do not allow.
    const std::size_t begin = collected.size();
    collected.resize(begin + dataBytes);
    std::copy_n(data + kLaterHeaderBytes, dataBytes, collected.begin() + static_cast<std::ptrdiff_t>(begin));
    if (last) {
        message = std::move(found->message);
        unfinished_.erase(found);
        return Received::Message;
    }
    ++found->nextIndex;
    std::rotate(found, found + 1, unfinished_.end());
    return Received::Nothing;
}

std::vector<Assembler::InProgress>::iterator Assembler::Find(std::uint8_t number) {
    return std::find_if(unfinished_.begin(), unfinished_.end(), [number](const InProgress& candidate) {
        return candidate.number == number;
    });
}

void Assembler::Drop(std::uint8_t number) {
    const auto found = Find(number);
    if (found != unfinished_.end()) {
        unfinished_.erase(found);
    }
}

KeptKey KeyOf(const Message& message) {
    return {message.feature, message.version, message.slot};
}

bool KeptStore::Put(SharedMessage message) {
    if (message == nullptr || !message->kept || !IsValid(*message)) {
        return false;
    }
    const KeptKey key = KeyOf(*message);
    if (message->Removes()) {
        Remove(key);
        return true;
    }
    const auto old = messages_.find(key);
    const bool replaces = old != messages_.end();
    const std::size_t otherBytes = bytes_ - (replaces ? CostOf(*old->second) : 0);
    const std::size_t cost = CostOf(*message);
    if (cost > maxBytes_ || otherBytes > maxBytes_ - cost || (!replaces && messages_.size() >= maxEntries_)) {
        return false;
    }
    messages_[key] = std::move(message);
    bytes_ = otherBytes + cost;
    return true;
}

void KeptStore::Remove(const KeptKey& key) {
    const auto found = messages_.find(key);
    if (found != messages_.end()) {
        bytes_ -= CostOf(*found->second);
        messages_.erase(found);
    }
}

void KeptStore::Clear() {
    messages_.clear();
    bytes_ = 0;
}

SharedMessage KeptStore::Find(const KeptKey& key) const {
    const auto found = messages_.find(key);
    return found == messages_.end() ? nullptr : found->second;
}

bool SendQueue::Add(SharedMessage message) {
    if (message == nullptr || !CanSend(*message)) {
        return false;
    }
    if (message->kept) {
        AddKeptMessage(std::move(message));
        return true;
    }
    const std::size_t cost = CostOf(*message);
    if (cost > maxBytes_ || bytes_ > maxBytes_ - cost) {
        return false;
    }
    bytes_ += cost;
    waiting_.push_back(std::move(message));
    return true;
}

void SendQueue::AddKeptMessage(SharedMessage message) {
    const KeptKey key = KeyOf(*message);
    const auto hasKey = [&key](const Message& other) {
        return other.kept && KeyOf(other) == key;
    };
    const auto waiting = std::find_if(waiting_.begin(), waiting_.end(), [&hasKey](const SharedMessage& other) {
        return hasKey(*other);
    });
    if (message->Removes()) {
        const bool halfSent = !writer_.Done() && hasKey(*writer_.Current());
        if (halfSent || held_.count(key) == 0) {
            if (waiting != waiting_.end()) {
                waiting_.erase(waiting);
            }
            if (halfSent) {
                // With the same number, the receiver drops the half that it has.
                writer_ = PartWriter(std::move(message), writer_.Number());
            }
            return;
        }
    }
    if (waiting != waiting_.end()) {
        *waiting = std::move(message);
    } else {
        waiting_.push_back(std::move(message));
    }
}

void SendQueue::AddKept(const KeptStore& store, const features::Policy& used) {
    for (const auto& entry : store.Messages()) {
        if (IsUsed(*entry.second, used)) {
            Add(entry.second);
        }
    }
}

// The server's store stays below its limit. If a message would take the receiver above its own, which is higher, the
// receiver still holds something that the store no longer does, and the message that makes it smaller waits here.
std::deque<SharedMessage>::iterator SendQueue::NextWaiting() {
    const auto first = waiting_.begin();
    if (first == waiting_.end() || !(*first)->kept ||
        allHeldBytes_ - HeldBytes(KeyOf(**first)) + SlotCostAfter(**first) <= kMaxHeldBytes) {
        return first;
    }
    const auto smaller = std::find_if(first, waiting_.end(), [this](const SharedMessage& message) {
        return message->kept && SlotCostAfter(*message) < HeldBytes(KeyOf(*message));
    });
    return smaller == waiting_.end() ? first : smaller;
}

std::size_t SendQueue::HeldBytes(const KeptKey& key) const {
    const auto found = held_.find(key);
    return found == held_.end() ? 0 : found->second;
}

void SendQueue::SetHeldBytes(const KeptKey& key, std::size_t bytes) {
    allHeldBytes_ = allHeldBytes_ - HeldBytes(key) + bytes;
    if (bytes == 0) {
        held_.erase(key);
    } else {
        held_[key] = bytes;
    }
}

bool SendQueue::Next(std::size_t room, Part& part) {
    const bool starts = writer_.Done();
    const auto waiting = starts ? NextWaiting() : waiting_.end();
    if (starts && waiting == waiting_.end()) {
        return false;
    }
    // A message counts as waiting, and can still be replaced, until there is room for its first part.
    PartWriter next = starts ? PartWriter(*waiting, static_cast<std::uint8_t>(nextNumber_)) : writer_;
    if (next.NextPartBytes() + kEngineHeaderBytes > room) {
        return false;
    }
    if (starts) {
        waiting_.erase(waiting);
        nextNumber_ = (nextNumber_ + 1) % kServerNumbers;
    }

    const SharedMessage message = next.Current();
    part = next.Next();
    writer_ = std::move(next);
    if (message->kept) {
        SetHeldBytes(KeyOf(*message), SlotCostAfter(*message));
    } else if (writer_.Done()) {
        bytes_ -= CostOf(*message);
    }
    return true;
}

void SendQueue::Clear() {
    writer_ = {};
    waiting_.clear();
    held_.clear();
    allHeldBytes_ = 0;
    bytes_ = 0;
}

std::size_t Pace::Room(double now, double rate) {
    if (!std::isfinite(now)) {
        return 0;
    }
    // Also takes the lowest rate for one that is not a number.
    const double knownRate = rate > kMinRate ? rate : kMinRate;
    const double bytesPerSecond = std::min(knownRate * kShareOfRate, kMaxBytesPerSecond);
    const double burst = std::max(bytesPerSecond * kBurstSeconds, static_cast<double>(kMaxPartBytesOnWire));
    if (!started_) {
        started_ = true;
        room_ = burst;
    } else if (now > last_) {
        room_ += (now - last_) * bytesPerSecond;
    }
    last_ = now;
    room_ = std::min(room_, burst);
    return room_ > 0.0 ? static_cast<std::size_t>(room_) : 0;
}

} // namespace cse::messages
