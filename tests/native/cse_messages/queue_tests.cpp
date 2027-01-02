// Checks what one receiver gets, in which order and how much at once.
#include "test_messages.h"

#include <algorithm>
#include <set>
#include <utility>

using namespace test;

namespace {
constexpr std::size_t kAnyRoom = 10000;

// A client: everything that arrived, in order, and what it holds now.
struct Receiver {
    Assembler assembler;
    KeptStore store{kMaxKeptBytes};
    std::vector<Message> messages;
    std::size_t parts = 0;

    // Returns whether the queue had a part.
    bool Get(SendQueue& queue, std::size_t room = kAnyRoom) {
        Part part;
        if (!queue.Next(room, part)) {
            return false;
        }
        ++parts;
        assert(part.size > 0 && part.size <= kMaxPartBytes && part.BytesOnWire() <= room);
        Message message;
        if (assembler.Receive(part.bytes.data(), part.size, kUsed, message) == Received::Message) {
            if (message.kept) {
                assert(store.Put(Share(message)));
            }
            messages.push_back(std::move(message));
        }
        return true;
    }

    void GetAll(SendQueue& queue) {
        while (Get(queue)) {
        }
        assert(queue.Empty() && queue.Bytes() == 0 && assembler.Unfinished() == 0);
    }
};

void Expect(const Receiver& receiver, const std::vector<Message>& expected) {
    assert(receiver.messages.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        assert(Same(receiver.messages[i], expected[i]));
    }
}

void TestOrder() {
    SendQueue queue;
    Part part;
    part.size = 5;
    assert(queue.Empty() && !queue.Next(kAnyRoom, part) && part.size == 5);
    const std::vector<Message> messages = {Ordinary({1}), Kept(2, Pattern(400)), Ordinary(Pattern(1000)),
        Kept(3, {4}, 3, 2), Ordinary({}), Ordinary({1})};
    for (const Message& message : messages) {
        assert(queue.Add(Share(message)) && !queue.Empty());
    }
    Receiver receiver;
    receiver.GetAll(queue);
    Expect(receiver, messages);
}

void TestNumbers() {
    SendQueue queue;
    for (unsigned i = 0; i < 2 * kServerNumbers + 1; ++i) {
        assert(queue.Add(Share(Ordinary({1}))));
        Part part;
        assert(queue.Next(kAnyRoom, part));
        assert(part.bytes[2] == i % kServerNumbers);
    }
}

void TestRefused() {
    SendQueue queue;
    assert(!queue.Add(nullptr) && !queue.Add(Share(Ordinary({1}, 0))) && !queue.Add(Share(Kept(1, {1}, 1, 10))));
    assert(!queue.Add(Share(Ordinary(Bytes(kMaxSentBytes + 1)))));
    assert(!queue.Add(Share(Kept(0, Bytes(kMaxSentBytes + 1)))));
    assert(queue.Empty());
    assert(queue.Add(Share(Ordinary(Bytes(kMaxSentBytes)))) && queue.Add(Share(Kept(0, Bytes(kMaxSentBytes)))));
}

void TestByteLimit() {
    const std::size_t cost = 300 + kEntryCost;
    SendQueue queue(2 * cost);
    assert(!queue.Add(Share(Ordinary(Bytes(2 * cost - kEntryCost + 1)))));
    assert(queue.Add(Share(Ordinary(Pattern(300)))) && queue.Add(Share(Ordinary(Pattern(300)))));
    assert(queue.Bytes() == 2 * cost && !queue.Add(Share(Ordinary({}))));
    // The state of a feature must not get lost.
    assert(queue.Add(Share(Kept(1, Pattern(500)))) && queue.Bytes() == 2 * cost);
    // A message counts until its last part.
    Receiver receiver;
    assert(receiver.Get(queue) && queue.Bytes() == 2 * cost && !queue.Add(Share(Ordinary({}))));
    assert(receiver.Get(queue) && queue.Bytes() == cost && queue.Add(Share(Ordinary({}))));
    receiver.GetAll(queue);
    assert(receiver.messages.size() == 4);

    SendQueue full;
    for (std::size_t i = 0; i < kMaxQueuedBytes / kEntryCost; ++i) {
        assert(full.Add(Share(Ordinary({}))));
    }
    assert(!full.Add(Share(Ordinary({}))) && full.Bytes() == kMaxQueuedBytes);
}

void TestRoom() {
    SendQueue queue;
    assert(queue.Add(Share(Kept(1, Pattern(kMaxPartBytes)))) && queue.Add(Share(Ordinary({1, 2}))));
    Receiver receiver;
    // Parts are not made smaller to fit.
    assert(!receiver.Get(queue, 0) && !receiver.Get(queue, kMaxPartBytesOnWire - 1));
    // Nothing of it was sent, so it can still be replaced.
    assert(queue.Add(Share(Kept(1, Pattern(kMaxPartBytes, 1)))));
    assert(receiver.Get(queue, kMaxPartBytesOnWire));
    const std::size_t restBytes = kLaterHeaderBytes + kFirstHeaderBytes + kEngineHeaderBytes;
    assert(!receiver.Get(queue, restBytes - 1) && receiver.Get(queue, restBytes));
    const std::size_t smallBytes = kFirstHeaderBytes + 2 + kEngineHeaderBytes;
    assert(!receiver.Get(queue, smallBytes - 1) && receiver.Get(queue, smallBytes));
    receiver.GetAll(queue);
    Expect(receiver, {Kept(1, Pattern(kMaxPartBytes, 1)), Ordinary({1, 2})});
}

void TestReplacedWhileWaiting() {
    SendQueue queue;
    for (const Message& message : {Ordinary({1}), Kept(1, {10}), Ordinary({2}), Kept(2, {20}), Kept(1, {11}, 3, 2),
                                   Kept(1, {12})}) {
        assert(queue.Add(Share(message)));
    }
    Receiver receiver;
    receiver.GetAll(queue);
    // It keeps its place. Other slots and features are not affected.
    Expect(receiver, {Ordinary({1}), Kept(1, {12}), Ordinary({2}), Kept(2, {20}), Kept(1, {11}, 3, 2)});
}

void TestReplacedWhileHalfSent() {
    SendQueue queue;
    Receiver receiver;
    assert(queue.Add(Share(Kept(1, Pattern(600)))) && receiver.Get(queue));
    // The half goes on. Starting again each time could mean that none ever arrives.
    assert(queue.Add(Share(Kept(1, {1}))) && queue.Add(Share(Ordinary({5}))) && queue.Add(Share(Kept(1, {2}))));
    receiver.GetAll(queue);
    Expect(receiver, {Kept(1, Pattern(600)), Kept(1, {2}), Ordinary({5})});
}

void TestRemovedWhileWaiting() {
    SendQueue queue;
    Receiver receiver;
    // The receiver never got it, so it hears nothing of it.
    assert(queue.Add(Share(Kept(1, {1}))) && queue.Add(Share(Kept(1, {}))) && queue.Empty());
    assert(queue.Add(Share(Kept(1, {}))) && queue.Empty());
    // It has an older one, so it gets only the removal.
    assert(queue.Add(Share(Kept(1, {1}))));
    receiver.GetAll(queue);
    assert(queue.Add(Share(Kept(1, {2}))) && queue.Add(Share(Ordinary({5}))) && queue.Add(Share(Kept(1, {}))));
    receiver.GetAll(queue);
    Expect(receiver, {Kept(1, {1}), Kept(1, {}), Ordinary({5})});
    assert(receiver.store.Messages().empty());
    // Once removed, it is a slot that the receiver does not have.
    assert(queue.Add(Share(Kept(1, {}))) && queue.Empty());
    // A new message takes the place of a removal that waits.
    assert(queue.Add(Share(Kept(1, {3}))));
    receiver.GetAll(queue);
    assert(queue.Add(Share(Kept(1, {}))) && queue.Add(Share(Kept(1, {4}))));
    receiver.GetAll(queue);
    assert(receiver.messages.size() == 5 && receiver.store.Find({1, 1, 1})->data == Bytes{4});
    // Another version of the same slot is another one.
    assert(queue.Add(Share(Kept(1, {}, 1, 2))) && queue.Empty());
}

void TestRemovedWhileHalfSent() {
    SendQueue queue;
    Receiver receiver;
    assert(queue.Add(Share(Kept(1, {1}))));
    receiver.GetAll(queue);
    assert(queue.Add(Share(Kept(1, Pattern(kMaxSentBytes)))) && receiver.Get(queue) && receiver.Get(queue));
    assert(queue.Add(Share(Kept(1, {2}))) && queue.Add(Share(Ordinary({5}))) && queue.Add(Share(Kept(1, {}))));
    assert(receiver.assembler.Unfinished() == 1);
    receiver.GetAll(queue);
    // The rest of the large message is not sent.
    Expect(receiver, {Kept(1, {1}), Kept(1, {}), Ordinary({5})});
    assert(receiver.parts == 5 && receiver.store.Messages().empty());

    // Set again before the removal went out.
    assert(queue.Add(Share(Kept(1, Pattern(600)))) && receiver.Get(queue));
    assert(queue.Add(Share(Kept(1, {}))) && queue.Add(Share(Kept(1, {6}))));
    receiver.GetAll(queue);
    assert(receiver.store.Find({1, 1, 1})->data == Bytes{6});
    // And removed, set and removed.
    assert(queue.Add(Share(Kept(1, Pattern(600)))) && receiver.Get(queue));
    assert(queue.Add(Share(Kept(1, {}))) && queue.Add(Share(Kept(1, {7}))) && queue.Add(Share(Kept(1, {}))));
    receiver.GetAll(queue);
    assert(receiver.store.Messages().empty());
}

void TestKeptForNewReceiver() {
    KeptStore store(kMaxKeptSentBytes);
    for (const Message& message : {Kept(2, Pattern(300)), Kept(1, {1}), Kept(1, {2}, 1, 2), Kept(0, {3}, 2, 1),
                                   Kept(0, {4}, 3, 2)}) {
        assert(store.Put(Share(message)));
    }
    const SharedMessage shared = store.Find({1, 1, 2});
    SendQueue first;
    SendQueue second;
    first.AddKept(store, kUsed);
    second.AddKept(store, kUsed);
    // The test, the store and both queues.
    assert(shared.use_count() == 4);
    // What changes afterwards does not change what is on its way.
    store.Clear();
    const std::vector<Message> expected = {Kept(1, {1}), Kept(2, Pattern(300)), Kept(0, {4}, 3, 2)};
    for (SendQueue* queue : {&first, &second}) {
        Receiver receiver;
        receiver.GetAll(*queue);
        Expect(receiver, expected);
    }
    assert(shared.use_count() == 1);
    first.AddKept(store, kUsed);
    assert(first.Empty());
}

// Plugins move nearly everything that a server keeps from slot to slot, faster than the receiver gets it. The data
// that a slot had before must not pile up in the receiver, whether the slot is emptied or gets less.
void TestMovedFromSlotToSlot() {
    constexpr std::uint8_t kSlots = 6;
    constexpr std::size_t kLargeBytes = 16000;
    for (const Bytes& rest : {Bytes{}, Bytes{1}}) {
        KeptStore store(kMaxKeptSentBytes);
        SendQueue queue;
        Receiver receiver;
        const auto keep = [&store, &queue](std::uint8_t slot, Bytes data) {
            const SharedMessage message = Share(Kept(slot, std::move(data)));
            assert(store.Put(message) && queue.Add(message));
        };
        for (std::uint8_t slot = 0; slot < kSlots; ++slot) {
            keep(slot, {1});
        }
        for (std::uint8_t slot = 0; slot < kSlots; ++slot) {
            if (slot > 0) {
                keep(static_cast<std::uint8_t>(slot - 1), rest);
            }
            keep(slot, Pattern(kLargeBytes, slot));
            // Time for one message.
            const std::size_t before = receiver.messages.size();
            while (receiver.messages.size() == before) {
                assert(receiver.Get(queue));
            }
            assert(receiver.store.Bytes() <= kMaxHeldBytes);
        }
        while (receiver.Get(queue)) {
            assert(receiver.store.Bytes() <= kMaxHeldBytes);
        }
        assert(receiver.store.Messages().size() == store.Messages().size());
        for (const auto& [key, message] : store.Messages()) {
            assert(Same(*receiver.store.Find(key), *message));
        }
    }
}

// One slot shrinks while another grows, again and again, and together they fill the store. Messages that make a slot
// smaller may go first, but the others must not wait until the changes end.
void TestOthersWhileSlotsChange() {
    constexpr std::size_t kMovedBytes = 50;
    constexpr std::size_t kLargeBytes = 15000;
    constexpr std::size_t kBothBytes = kMaxKeptSentBytes - 2 * kEntryCost;
    // About what a player with a rate of 20000 gets in a second.
    constexpr int kPartsPerChange = 25;
    constexpr std::size_t kChangesBefore = 20;
    constexpr std::size_t kMostChangesToWait = 20;
    constexpr std::size_t kChanges = kChangesBefore + kMostChangesToWait;
    KeptStore store(kMaxKeptSentBytes);
    SendQueue queue;
    Receiver receiver;
    const auto keep = [&store, &queue](std::uint8_t slot, std::size_t bytes) {
        const SharedMessage message = Share(Kept(slot, Pattern(bytes, slot)));
        assert(store.Put(message) && queue.Add(message));
    };
    const Message ordinary = Ordinary({1});
    for (std::size_t change = 0; change < kChanges; ++change) {
        const std::size_t large = kLargeBytes - change * kMovedBytes;
        keep(0, large);
        keep(1, kBothBytes - large);
        if (change == kChangesBefore) {
            assert(queue.Add(Share(ordinary)));
        }
        for (int part = 0; part < kPartsPerChange; ++part) {
            receiver.Get(queue);
        }
    }
    assert(std::any_of(receiver.messages.begin(), receiver.messages.end(), [&ordinary](const Message& message) {
        return Same(message, ordinary);
    }));
}

void TestClear() {
    SendQueue queue;
    Receiver old;
    const SharedMessage large = Share(Kept(1, Pattern(600)));
    assert(queue.Add(large) && queue.Add(Share(Ordinary(Pattern(600)))) && old.Get(queue));
    queue.Clear();
    assert(queue.Empty() && queue.Bytes() == 0 && large.use_count() == 1);
    // The new receiver has no slots.
    assert(queue.Add(Share(Kept(1, {}))) && queue.Empty());
    assert(queue.Add(large) && queue.Add(Share(Ordinary({1}))));
    Receiver receiver;
    receiver.GetAll(queue);
    Expect(receiver, {*large, Ordinary({1})});
}

// Changes slots at random while parts go out. In the end the receiver must hold what the store holds.
void TestSameState() {
    std::uint32_t random = 1;
    const auto below = [&random](std::uint32_t limit) {
        random = random * 1664525 + 1013904223;
        return (random >> 16) % limit;
    };
    for (unsigned round = 0; round < 200; ++round) {
        KeptStore store(kMaxKeptSentBytes);
        SendQueue queue;
        Receiver receiver;
        std::vector<Message> ordinary;
        for (unsigned step = 0; step < 100; ++step) {
            const std::uint8_t slot = static_cast<std::uint8_t>(below(3));
            const std::size_t size = below(4) == 0 ? 0 : below(700);
            if (below(4) == 0) {
                const SharedMessage message = Share(Ordinary(Pattern(size, step)));
                if (queue.Add(message)) {
                    ordinary.push_back(*message);
                }
            } else {
                const SharedMessage message = Share(Kept(slot, Pattern(size, step)));
                assert(store.Put(message) && queue.Add(message));
            }
            for (unsigned part = below(4); part > 0; --part) {
                receiver.Get(queue);
            }
        }
        receiver.GetAll(queue);
        assert(receiver.store.Messages().size() == store.Messages().size() && receiver.store.Bytes() == store.Bytes());
        for (const auto& [key, message] : store.Messages()) {
            assert(Same(*receiver.store.Find(key), *message));
        }
        std::size_t next = 0;
        for (const Message& message : receiver.messages) {
            assert(message.kept || Same(message, ordinary[next++]));
        }
        assert(next == ordinary.size());
    }
}
} // namespace

int main() {
    TestOrder();
    TestNumbers();
    TestRefused();
    TestByteLimit();
    TestRoom();
    TestReplacedWhileWaiting();
    TestReplacedWhileHalfSent();
    TestRemovedWhileWaiting();
    TestRemovedWhileHalfSent();
    TestKeptForNewReceiver();
    TestMovedFromSlotToSlot();
    TestOthersWhileSlotsChange();
    TestClear();
    TestSameState();
}
