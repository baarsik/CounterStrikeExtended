// Checks the store of kept messages: replacing, removing and its limits.
#include "test_messages.h"

using namespace test;

namespace {
constexpr std::size_t kLimit = 1000;
constexpr std::size_t kLargest = kLimit - kEntryCost;

void TestReplacing() {
    KeptStore store(kLimit);
    const SharedMessage first = Share(Kept(1, {1, 2, 3}));
    assert(store.Put(first) && store.Bytes() == 3 + kEntryCost);
    // The payload is shared, not copied.
    assert(store.Find({1, 1, 1}) == first);
    assert(first.use_count() == 2);
    assert(store.Put(Share(Kept(1, {4}))) && store.Bytes() == 1 + kEntryCost && store.Messages().size() == 1);
    assert(store.Find({1, 1, 1})->data == Bytes{4} && first.use_count() == 1);

    // Another slot, version or feature is another entry. They come in the order of their keys.
    assert(store.Put(Share(Kept(1, {7}, 2, 1))) && store.Put(Share(Kept(1, {6}, 1, 2))));
    assert(store.Put(Share(Kept(2, {5}))) && store.Messages().size() == 4);
    Bytes order;
    for (const auto& [key, message] : store.Messages()) {
        assert(key == KeyOf(*message));
        order.push_back(message->data[0]);
    }
    assert((order == Bytes{4, 5, 6, 7}) && store.Bytes() == 4 * (1 + kEntryCost));
    store.Clear();
    assert(store.Messages().empty() && store.Bytes() == 0);
}

void TestRemoving() {
    KeptStore store(kLimit);
    assert(store.Put(Share(Kept(1, {}))) && store.Messages().empty() && store.Bytes() == 0);
    for (std::uint8_t slot = 0; slot < 4; ++slot) {
        assert(store.Put(Share(Kept(slot, {slot}, slot % 2 == 0 ? std::uint8_t{1} : std::uint8_t{3}))));
    }
    assert(store.Put(Share(Kept(0, {}))) && store.Find({1, 1, 0}) == nullptr && store.Messages().size() == 3);
    store.Remove({1, 1, 2});
    store.Remove({1, 1, 2});
    assert(store.Messages().size() == 2 && store.Bytes() == 2 * (1 + kEntryCost));
    store.RemoveIf([](const Message& message) { return message.slot == 1; });
    assert(store.Messages().size() == 1 && store.Find({3, 1, 3}) != nullptr && store.Bytes() == 1 + kEntryCost);
    store.RemoveIf([](const Message& message) { return message.feature == 3; });
    assert(store.Messages().empty() && store.Bytes() == 0);
}

void TestLimits() {
    KeptStore store(kLimit);
    assert(!store.Put(nullptr) && !store.Put(Share(Ordinary({1}))) && !store.Put(Share(Kept(0, {1}, 0))));
    assert(!store.Put(Share(Kept(0, Bytes(kLargest + 1)))) && store.Messages().empty());
    assert(store.Put(Share(Kept(0, Bytes(kLargest)))) && store.Bytes() == kLimit);
    // A full store still takes what it already holds, and an empty message.
    assert(!store.Put(Share(Kept(1, {1}))) && store.Put(Share(Kept(1, {}))));
    assert(store.Put(Share(Kept(0, Bytes(kLargest, 1)))) && !store.Put(Share(Kept(0, Bytes(kLargest + 1)))));
    assert(store.Find({1, 1, 0})->data == Bytes(kLargest, 1) && store.Bytes() == kLimit);
    assert(store.Put(Share(Kept(0, Bytes(kLargest - kEntryCost - 1)))) && store.Put(Share(Kept(1, {1}))));
    assert(store.Bytes() == kLimit);

    KeptStore few(kLimit, 2);
    assert(few.Put(Share(Kept(0, {1}))) && few.Put(Share(Kept(1, {1}))) && !few.Put(Share(Kept(2, {1}))));
    assert(few.Put(Share(Kept(1, {2}))) && few.Put(Share(Kept(1, {}))) && few.Put(Share(Kept(2, {1}))));

    // Entries with little data run into their cost on the server and into their number on the client.
    for (const auto& [maxBytes, entries] : {std::pair{kMaxKeptSentBytes, kMaxKeptSentBytes / (kEntryCost + 1)},
                                           std::pair{kMaxKeptBytes, kMaxKeptEntries}}) {
        KeptStore full(maxBytes);
        std::size_t stored = 0;
        for (unsigned key = 0; key < 2 * kMaxKeptEntries; ++key) {
            stored += full.Put(Share(Kept(static_cast<std::uint8_t>(key & 0xff), {1},
                static_cast<std::uint8_t>(1 + (key >> 8))))) ? 1 : 0;
        }
        assert(stored == entries && full.Messages().size() == entries && full.Bytes() == entries * (kEntryCost + 1));
    }
}
} // namespace

int main() {
    TestReplacing();
    TestRemoving();
    TestLimits();
}
