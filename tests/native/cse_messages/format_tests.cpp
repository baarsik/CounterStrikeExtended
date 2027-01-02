// Checks the bytes of extension messages, and that a receiver puts them together and refuses everything else.
#include "test_messages.h"

#include <algorithm>
#include <utility>

using namespace test;

namespace {
constexpr std::size_t kFirstDataBytes = kMaxPartBytes - kFirstHeaderBytes;
constexpr std::size_t kLaterDataBytes = kMaxPartBytes - kLaterHeaderBytes;

Received Receive(Assembler& assembler, const Bytes& part, Message& message) {
    return assembler.Receive(part.data(), part.size(), kUsed, message);
}

void ExpectNothing(Assembler& assembler, const Bytes& part) {
    Message message = Ordinary({42});
    assert(Receive(assembler, part, message) == Received::Nothing && Same(message, Ordinary({42})));
}

// Expects the message with the last part and not before.
void ExpectMessage(Assembler& assembler, const std::vector<Bytes>& parts, const Message& expected) {
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        ExpectNothing(assembler, parts[i]);
    }
    Message message;
    assert(Receive(assembler, parts.back(), message) == Received::Message && Same(message, expected));
}

void TestBytes() {
    assert((PartsOf(Kept(7, {10, 11}, 3, 2), 5) == std::vector<Bytes>{{1, 7, 5, 3, 2, 7, 2, 0, 0, 0, 10, 11}}));
    assert((PartsOf(Ordinary({}), 200) == std::vector<Bytes>{{1, 3, 200, 1, 1, 0, 0, 0, 0, 0}}));
    assert(ToBytes(ForgetKeptPart()) == Bytes{2});

    const Bytes data = Pattern(0x123);
    const std::vector<Bytes> parts = PartsOf(Kept(255, data), 127);
    assert(parts.size() == 2 && parts[0].size() == kMaxPartBytes);
    assert((Bytes(parts[0].begin(), parts[0].begin() + 10) == Bytes{1, 5, 127, 1, 1, 255, 0x23, 1, 0, 0}));
    assert((Bytes(parts[1].begin(), parts[1].begin() + 5) == Bytes{1, 2, 127, 1, 0}));
    assert(std::equal(parts[0].begin() + 10, parts[0].end(), data.begin()));
    assert(std::equal(parts[1].begin() + 5, parts[1].end(), data.begin() + kFirstDataBytes, data.end()));

    const std::vector<Bytes> largest = PartsOf(Ordinary(Pattern(kMaxMessageBytes)), 0);
    assert((Bytes(largest[0].begin() + 6, largest[0].begin() + 10) == Bytes{0, 0, 1, 0}));
    assert(largest[300][3] == 300 - 256 && largest[300][4] == 1);
}

void TestSizes() {
    const std::size_t twoParts = kFirstDataBytes + kLaterDataBytes;
    const std::pair<std::size_t, std::size_t> sizes[] = {{0, 1}, {1, 1}, {kFirstDataBytes, 1},
        {kFirstDataBytes + 1, 2}, {twoParts, 2}, {twoParts + 1, 3}, {kMaxSentBytes, 88}, {kMaxMessageBytes, 351}};
    Assembler assembler;
    for (const auto& [size, count] : sizes) {
        for (const Message& message : {Ordinary(Pattern(size)), Kept(9, Pattern(size), 3, 2)}) {
            const std::vector<Bytes> parts = PartsOf(message, 3);
            assert(parts.size() == count);
            ExpectMessage(assembler, parts, message);
            assert(assembler.Unfinished() == 0);
        }
    }
}

void TestValidMessages() {
    assert(IsValid(Ordinary({}, 255, 9)) && IsValid(Kept(255, {})) && !Ordinary({}).Removes() && Kept(0, {}).Removes());
    assert(!Kept(0, {1}).Removes());
    Message withSlot = Ordinary({1});
    withSlot.slot = 1;
    for (const Message& bad : {Message{}, Ordinary({1}, 0), Ordinary({1}, 1, 0), Ordinary({1}, 1, 10), withSlot,
                              Ordinary(Bytes(kMaxMessageBytes + 1))}) {
        assert(!IsValid(bad) && !CanSend(bad) && PartsOf(bad, 0).empty());
    }
    assert(CanSend(Ordinary(Bytes(kMaxSentBytes))) && !CanSend(Ordinary(Bytes(kMaxSentBytes + 1))));
    assert(IsValid(Ordinary(Bytes(kMaxSentBytes + 1))));

    PartWriter none(nullptr, 1);
    assert(none.Done() && none.NextPartBytes() == 0 && none.Next().size == 0 && none.Current() == nullptr);
}

void TestVersionsInUse() {
    Assembler assembler;
    for (const Message& other : {Ordinary({1}, 1, 2), Ordinary({1}, 2, 1), Ordinary({1}, 3, 1), Ordinary({1}, 3, 3),
                                 Ordinary({1}, 4, 1), Ordinary({1}, 255, 9)}) {
        assert(!IsUsed(other, kUsed));
        ExpectNothing(assembler, PartsOf(other, 1)[0]);
        Message large = other;
        large.data = Pattern(1000);
        for (const Bytes& part : PartsOf(large, 1)) {
            ExpectNothing(assembler, part);
            assert(assembler.Unfinished() == 0);
        }
    }
    assert(!IsUsed(Ordinary({}, 2, 0), kUsed) && !IsUsed(Ordinary({}), {}));
}

void TestSkippedParts() {
    const Message large = Ordinary(Pattern(500));
    const std::vector<Bytes> parts = PartsOf(large, 1);
    Assembler assembler;
    ExpectNothing(assembler, parts[0]);
    // Unknown kinds, short parts, unknown flags and parts of unknown messages do not disturb one in progress.
    for (const Bytes& skipped : {Bytes{}, Bytes{0}, Bytes{0, 3, 1}, Bytes{3, 1, 1, 1, 1, 0, 0, 0, 0, 0}, Bytes{255},
                                Bytes{1}, Bytes{1, 1}, Bytes{2, 0}, Bytes{1, 8, 1, 1, 0}, Bytes{1, 128, 1, 1, 0},
                                Bytes{1, 0, 2, 1, 0, 7}, Bytes{1, 2, 2, 1, 0, 7}}) {
        ExpectNothing(assembler, skipped);
    }
    Message message;
    assert(assembler.Receive(nullptr, 10, kUsed, message) == Received::Nothing);
    ExpectMessage(assembler, {parts[1], parts[2]}, large);

    // A complete message with a field that is not allowed.
    const Bytes good = {1, 3, 1, 1, 1, 0, 1, 0, 0, 0, 9};
    struct Change {
        std::size_t position;
        std::uint8_t value;
    };
    const Change changes[] = {{1, 11}, {3, 0}, {4, 0}, {4, 10}, {5, 1}, {6, 0}, {6, 2}, {7, 1}, {8, 1}, {9, 128}};
    for (const auto& [position, value] : changes) {
        Bytes bad = good;
        bad[position] = value;
        ExpectNothing(assembler, bad);
    }
    for (std::size_t size = 0; size < good.size(); ++size) {
        ExpectNothing(assembler, Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size)));
    }
    ExpectMessage(assembler, {good}, Ordinary({9}));
    assert(assembler.Unfinished() == 0);
}

void TestTotals() {
    Assembler assembler;
    // One more than the limit is refused before anything is stored, the limit is not.
    ExpectNothing(assembler, {1, 1, 1, 1, 1, 0, 1, 0, 1, 0, 9});
    ExpectNothing(assembler, {1, 1, 2, 1, 1, 0, 255, 255, 255, 255, 9});
    assert(assembler.Unfinished() == 0);
    ExpectNothing(assembler, {1, 1, 1, 1, 1, 0, 0, 0, 1, 0, 9});
    assert(assembler.Unfinished() == 1);
    assembler.Clear();
    assert(assembler.Unfinished() == 0);

    const Bytes first = {1, 1, 1, 1, 1, 0, 3, 0, 0, 0, 7};
    // The last part comes too early, and more data than announced with and without the last flag.
    for (const Bytes& bad : {Bytes{1, 2, 1, 1, 0, 8}, Bytes{1, 2, 1, 1, 0, 8, 9, 10}, Bytes{1, 0, 1, 1, 0, 8, 9, 10}}) {
        ExpectNothing(assembler, first);
        ExpectNothing(assembler, bad);
        assert(assembler.Unfinished() == 0);
        ExpectNothing(assembler, {1, 2, 1, 1, 0, 8, 9});
    }
    // Parts of any size are fine, also empty ones.
    const Bytes empty = {1, 0, 1, 1, 0};
    ExpectMessage(assembler, {first, empty, {1, 0, 1, 2, 0, 8, 9}, {1, 2, 1, 3, 0}}, Ordinary({7, 8, 9}));
}

void TestPositions() {
    const Message message = Ordinary(Pattern(900));
    const std::vector<Bytes> parts = PartsOf(message, 1);
    assert(parts.size() == 5);
    Assembler assembler;
    for (std::size_t missing = 0; missing < parts.size(); ++missing) {
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (i != missing) {
                ExpectNothing(assembler, parts[i]);
            }
        }
        assembler.Clear();
    }
    for (std::size_t repeated = 1; repeated + 1 < parts.size(); ++repeated) {
        for (std::size_t i = 0; i < parts.size(); ++i) {
            ExpectNothing(assembler, parts[i]);
            if (i == repeated) {
                ExpectNothing(assembler, parts[i]);
                assert(assembler.Unfinished() == 0);
            }
        }
    }
    // A later part that ends before its position.
    ExpectNothing(assembler, parts[0]);
    ExpectNothing(assembler, {1, 0, 1, 1});
    assert(assembler.Unfinished() == 0);

    // Empty parts cannot go on until the position starts again at 0.
    ExpectNothing(assembler, {1, 1, 1, 1, 1, 0, 1, 0, 0, 0});
    for (unsigned index = 1; index <= UINT16_MAX; ++index) {
        ExpectNothing(assembler, {1, 0, 1, static_cast<std::uint8_t>(index & 0xff),
            static_cast<std::uint8_t>(index >> 8)});
    }
    assert(assembler.Unfinished() == 1);
    ExpectNothing(assembler, {1, 2, 1, 0, 0, 9});
    assert(assembler.Unfinished() == 0);
}

void TestNumberAgain() {
    const Message message = Ordinary(Pattern(500));
    const std::vector<Bytes> parts = PartsOf(message, 1);
    // The same message again, another one, and one that fits into a part.
    Assembler assembler;
    ExpectNothing(assembler, parts[0]);
    ExpectNothing(assembler, parts[1]);
    ExpectMessage(assembler, parts, message);
    const Message other = Kept(4, Pattern(600, 1), 3, 2);
    ExpectNothing(assembler, parts[0]);
    ExpectMessage(assembler, PartsOf(other, 1), other);
    ExpectNothing(assembler, parts[0]);
    ExpectMessage(assembler, PartsOf(Kept(4, {}), 1), Kept(4, {}));
    assert(assembler.Unfinished() == 0);

    // A refused message ends the old one too, so that its later parts cannot complete it.
    for (Bytes refused : {PartsOf(Ordinary(Pattern(500, 9), 2), 1)[0], Bytes{1, 1, 1}, Bytes{1, 9, 1, 1, 1, 0},
                         Bytes{1, 1, 1, 1, 1, 0, 255, 255, 255, 255}}) {
        ExpectNothing(assembler, parts[0]);
        ExpectNothing(assembler, refused);
        assert(assembler.Unfinished() == 0);
        ExpectNothing(assembler, parts[1]);
        ExpectNothing(assembler, parts[2]);
    }
}

void TestInProgress() {
    std::vector<Message> messages;
    std::vector<std::vector<Bytes>> parts;
    const unsigned numbers[] = {0, kServerNumbers - 1, kFirstReplayNumber, 255, 7};
    for (const unsigned number : numbers) {
        messages.push_back(Ordinary(Pattern(500, number)));
        parts.push_back(PartsOf(messages.back(), static_cast<std::uint8_t>(number)));
    }
    Assembler assembler;
    for (std::size_t part = 0; part < 2; ++part) {
        for (std::size_t i = 0; i < kMaxUnfinishedMessages; ++i) {
            ExpectNothing(assembler, parts[i][part]);
        }
    }
    assert(assembler.Unfinished() == kMaxUnfinishedMessages);
    // What fits into one part needs no place.
    ExpectMessage(assembler, PartsOf(Ordinary({5}), 9), Ordinary({5}));
    for (std::size_t i = 0; i < kMaxUnfinishedMessages; ++i) {
        ExpectMessage(assembler, {parts[i][2]}, messages[i]);
    }

    // A fifth message takes the place of the one that has waited longest, here the second.
    for (std::size_t i = 0; i < kMaxUnfinishedMessages; ++i) {
        ExpectNothing(assembler, parts[i][0]);
    }
    ExpectNothing(assembler, parts[0][1]);
    ExpectNothing(assembler, parts[4][0]);
    assert(assembler.Unfinished() == kMaxUnfinishedMessages);
    ExpectNothing(assembler, parts[1][1]);
    ExpectMessage(assembler, {parts[0][2]}, messages[0]);
    ExpectMessage(assembler, {parts[2][1], parts[2][2]}, messages[2]);
    ExpectMessage(assembler, {parts[3][1], parts[3][2]}, messages[3]);
    ExpectMessage(assembler, {parts[4][1], parts[4][2]}, messages[4]);
    assert(assembler.Unfinished() == 0);
}

void TestForgetKept() {
    const Message message = Kept(1, Pattern(300));
    const std::vector<Bytes> parts = PartsOf(message, 1);
    Assembler assembler;
    ExpectNothing(assembler, parts[0]);
    Message unchanged = Ordinary({42});
    assert(Receive(assembler, ToBytes(ForgetKeptPart()), unchanged) == Received::ForgetKept);
    assert(Same(unchanged, Ordinary({42})));
    ExpectMessage(assembler, {parts[1]}, message);
}
} // namespace

int main() {
    TestBytes();
    TestSizes();
    TestValidMessages();
    TestVersionsInUse();
    TestSkippedParts();
    TestTotals();
    TestPositions();
    TestNumberAgain();
    TestInProgress();
    TestForgetKept();
}
