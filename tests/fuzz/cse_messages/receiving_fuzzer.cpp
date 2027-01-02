// Reads any bytes as the extension messages of a server: for each, its size in one byte and then its content.
#include "cse_messages.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <utility>

namespace {
using namespace cse::messages;

void Require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

// What was received can be sent again and then arrives unchanged.
void RequireSameAgain(const SharedMessage& message, const cse::features::Policy& used) {
    Assembler assembler;
    PartWriter writer(message, 0);
    Message copy;
    Received received = Received::Nothing;
    while (!writer.Done()) {
        Require(received == Received::Nothing);
        const std::size_t size = writer.NextPartBytes();
        const Part part = writer.Next();
        Require(part.size == size);
        received = assembler.Receive(part.bytes.data(), part.size, used, copy);
    }
    Require(received == Received::Message && KeyOf(copy) == KeyOf(*message) && copy.kept == message->kept &&
        copy.data == message->data);
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const cse::features::Policy used{1, {{1, false}, {2, false}, {0, false}, {9, true}}};
    Assembler assembler;
    KeptStore store(kMaxKeptBytes);
    while (size > 0) {
        const std::size_t partSize = std::min<std::size_t>(data[0], size - 1);
        Message message;
        const Received received = assembler.Receive(data + 1, partSize, used, message);
        data += 1 + partSize;
        size -= 1 + partSize;
        Require(assembler.Unfinished() <= kMaxUnfinishedMessages);
        if (received == Received::ForgetKept) {
            store.Clear();
        }
        if (received != Received::Message) {
            Require(message.feature == 0 && message.data.empty());
            continue;
        }
        Require(IsValid(message) && IsUsed(message, used));
        const SharedMessage shared = Share(std::move(message));
        RequireSameAgain(shared, used);
        if (!store.Put(shared)) {
            store.Remove(KeyOf(*shared));
        }
        Require(store.Bytes() <= kMaxKeptBytes && store.Messages().size() <= kMaxKeptEntries);
    }
    store.RemoveIf([](const Message&) { return true; });
    Require(store.Bytes() == 0 && store.Messages().empty());
    return 0;
}
