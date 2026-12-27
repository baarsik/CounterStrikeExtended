// Bit streams and the keyed container exist once for the proxy and once for the demo player; both run these cases.
#include "harness.h"

#include "HLTV/common/Bitbuffer.h"
#include "common/ObjectDictionary.h"

#include <cmath>
#include <limits>
#include <random>

namespace {
constexpr int BitsPerByte = 8;

// Bit-by-bit model of the wire format.
struct ReferenceStream {
    Bytes data;
    int position = 0;

    explicit ReferenceStream(std::size_t size) : data(size, 0) {}
    void Write(std::uint32_t value, int count) {
        for (int i = 0; i < count; ++i, ++position) {
            if ((value >> i & 1u) != 0) {
                data[position / BitsPerByte] |= static_cast<unsigned char>(1u << position % BitsPerByte);
            }
        }
    }
};

void TestReference() {
    constexpr int Rounds = 3000;
    constexpr int Capacity = 256;
    std::mt19937 random(7);
    for (int round = 0; round < Rounds; ++round) {
        struct Field {
            std::uint32_t value;
            int bits;
        };
        std::vector<Field> fields;
        ReferenceStream expected(Capacity);
        BitBuffer actual(Capacity);
        actual.StartBitMode();
        while (true) {
            const int bits = 1 + static_cast<int>(random() % 32);
            if (expected.position + bits > Capacity * BitsPerByte) {
                break;
            }
            const std::uint32_t mask = bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1;
            const std::uint32_t value = static_cast<std::uint32_t>(random()) & mask;
            expected.Write(value, bits);
            actual.WriteBits(value, bits);
            fields.push_back({value, bits});
        }
        actual.EndBitMode();
        Require(!actual.sizeError, "A write that fits was refused");
        Require(std::memcmp(actual.data, expected.data.data(), Capacity) == 0, "Written bits changed");

        // Read from an exactly sized allocation, so that a read past the end is an error under a sanitizer.
        Bytes copy(actual.data, actual.data + (expected.position + BitsPerByte - 1) / BitsPerByte);
        BitBuffer reader(copy.data(), static_cast<unsigned int>(copy.size()));
        reader.StartBitMode();
        for (const Field& field : fields) {
            Require(reader.PeekBits(field.bits) == field.value, "Peeked bits changed");
            Require(reader.ReadBits(field.bits) == field.value, "Read bits changed");
        }
        Require(!reader.sizeError, "A read that fits was refused");
    }

    BitBuffer bytes(32);
    bytes.WriteByte(0x12);
    bytes.WriteShort(-2);
    bytes.WriteLong(0x89ABCDEF);
    bytes.WriteFloat(1.5f);
    bytes.WriteString("text");
    Require(bytes.CurrentSize() == 16 && !bytes.sizeError, "Byte sizes changed");
    bytes.Reset();
    Require(bytes.ReadByte() == 0x12 && static_cast<short>(bytes.ReadShort()) == -2 && bytes.ReadLong() == 0x89ABCDEF &&
            bytes.ReadFloat() == 1.5f && std::string(bytes.ReadString()) == "text", "Byte values changed");
}

void TestHostile() {
    // Widths that no field has.
    for (const int bits : {-1, 33, 64, 255, 0x7FFFFFFF, std::numeric_limits<int>::min()}) {
        Bytes storage(16, 0xFF);
        BitBuffer reader(storage.data(), static_cast<unsigned int>(storage.size()));
        reader.StartBitMode();
        reader.ReadBits(bits);
        Require(reader.sizeError, "A read of " + std::to_string(bits) + " bits was accepted");
        BitBuffer writer(16);
        writer.StartBitMode();
        writer.WriteBits(0xFFFFFFFFu, bits);
        Require(writer.sizeError, "A write of " + std::to_string(bits) + " bits was accepted");
    }
    // Byte counts outside the data.
    for (const int count : {-1, 17, 0x7FFFFFFF, std::numeric_limits<int>::min()}) {
        Bytes storage(16, 1);
        Bytes out(16, 0);
        BitBuffer reader(storage.data(), static_cast<unsigned int>(storage.size()));
        Require(!reader.ReadBuf(count, out.data()) && reader.sizeError, "A bad block was read");
        BitBuffer skipper(storage.data(), static_cast<unsigned int>(storage.size()));
        skipper.SkipBytes(count);
        Require(skipper.sizeError && skipper.ReadByte() == -1, "A bad skip was accepted");
    }
    // A copy never takes bytes from behind its source, and never writes past its target.
    for (const int count : {5, 100}) {
        Bytes source(4, 7);
        BitBuffer from(source.data(), static_cast<unsigned int>(source.size()));
        BitBuffer to(64);
        to.WriteBuf(&from, count);
        Require(from.sizeError && to.CurrentSize() == 0, "Bytes behind a source were copied");
    }
    BitBuffer small(4);
    small.WriteBuf("12345", 5);
    Require(small.sizeError, "A block larger than its target was written");
    BitBuffer text(4);
    text.WriteString("12345");
    Require(text.sizeError, "A text larger than its target was written");

    // Text without an end, and text longer than the shared result.
    Bytes open(10000, 'a');
    BitBuffer reader(open.data(), static_cast<unsigned int>(open.size()));
    Require(std::strlen(reader.ReadString()) < 8192, "A long text was not cut");
    BitBuffer bitReader(open.data(), static_cast<unsigned int>(open.size()));
    bitReader.StartBitMode();
    bitReader.ReadBits(4);
    Require(std::strlen(bitReader.ReadBitString()) < 8192, "A long bit text was not cut");
}

void TestDictionary() {
    constexpr float NotANumber = std::numeric_limits<float>::quiet_NaN();
    int objects[4] = {};
    ObjectDictionary dictionary;
    dictionary.Init();
    Require(dictionary.FindClosestKey(1.0f) == nullptr && dictionary.GetFirst() == nullptr,
        "An empty list has an entry");

    Require(dictionary.Add(&objects[0], 5.0f), "An entry was not added");
    // One entry is the closest for every key.
    for (const float key : {-100.0f, 5.0f, 100.0f}) {
        Require(dictionary.FindClosestKey(key) == &objects[0], "The only entry was not found");
    }
    dictionary.Add(&objects[1], NotANumber);
    dictionary.Add(&objects[2], 1.0f);
    dictionary.Add(&objects[3], 9.0f);
    dictionary.FindClosestKey(NotANumber);
    dictionary.FindExactKey(NotANumber);
    dictionary.RemoveKey(NotANumber);
    Require(dictionary.FindExactKey(1.0f) == &objects[2] && dictionary.FindExactKey(5.0f) == &objects[0] &&
            dictionary.FindExactKey(9.0f) == &objects[3], "A key that is not a number broke the order");
    Require(dictionary.GetFirst() == &objects[2] && dictionary.GetNext() == &objects[0], "The order changed");
    dictionary.Remove(&objects[0]);
    Require(dictionary.FindExactKey(5.0f) == nullptr && dictionary.FindExactKey(9.0f) == &objects[3],
        "A removed entry was found");
    dictionary.Clear(false);
    Require(dictionary.IsEmpty() && dictionary.FindClosestKey(1.0f) == nullptr, "A cleared list has an entry");
}

void TestDictionaryGrowth() {
    // Entries with one key between two others, as the camera commands of one demo frame after a step back in time. The
    // list moves to a larger place several times on the way.
    constexpr int Entries = 200;
    int objects[Entries] = {};
    int first = 0;
    int last = 0;
    ObjectDictionary dictionary;
    dictionary.Init();
    dictionary.Add(&first, 0.5f);
    dictionary.Add(&last, 9.0f);
    for (int& object : objects) {
        Require(dictionary.Add(&object, 1.0f), "An entry was not added");
    }
    Require(dictionary.CountElements() == Entries + 2, "Entries were lost");
    Require(dictionary.GetFirst() == &first, "The first entry moved");
    void* found = dictionary.GetNext();
    for (int& object : objects) {
        Require(found == &object, "Entries with one key changed their order");
        found = dictionary.GetNext();
    }
    Require(found == &last && dictionary.GetNext() == nullptr, "The last entry moved");
}
} // namespace

const Scenario commonScenarios[] = {
    {"bits-reference", TestReference},
    {"bits-hostile", TestHostile},
    {"dictionary", TestDictionary},
    {"dictionary-growth", TestDictionaryGrowth},
    {nullptr, nullptr},
};
