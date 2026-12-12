#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "bit_reader.h"

namespace cse::botbrain::demo {

// Field types of the engine's delta compression. Values are part of the protocol.
enum DeltaFieldType : std::uint32_t {
    DeltaByte = 1,
    DeltaShort = 2,
    DeltaFloat = 4,
    DeltaInteger = 8,
    DeltaAngle = 16,
    DeltaTimeWindow8 = 32,
    DeltaTimeWindowBig = 64,
    DeltaString = 128,
    DeltaSigned = 0x80000000u,
};

// Sizes of the engine structures that deltas decode into. Field offsets come
// from the server, so these bound them; the layouts have no pointers and are
// the same on every supported architecture.
constexpr std::size_t EntityStateBytes = 340;
constexpr std::size_t ClientDataBytes = 476;
constexpr std::size_t WeaponDataBytes = 88;
constexpr std::size_t EventArgsBytes = 72;

struct DeltaField {
    std::string name;
    std::uint32_t type = 0;
    int bits = 0;
    float premultiply = 1.0f;
    float postmultiply = 1.0f;
    int offset = 0;
    int size = 0;
};

// The bytes of one engine structure, laid out as the server's field offsets say.
using DeltaState = std::vector<std::uint8_t>;

class DeltaDescription {
public:
    DeltaDescription() = default;
    DeltaDescription(std::string name, std::vector<DeltaField> fields);

    // The built-in description used to decode svc_deltadescription field definitions.
    static const DeltaDescription &Meta();

    const std::string &Name() const {
        return m_name;
    }

    const std::vector<DeltaField> &Fields() const {
        return m_fields;
    }

    // The field with this name, such as "origin[0]", or null.
    const DeltaField *Find(const std::string &name) const;

    // Decodes one delta from "from" into "to", both bufferSize bytes after the
    // call, as the engine does: fields the delta leaves out are copied, and
    // fields outside the buffer are skipped. serverTime is the latest svc_time,
    // the base of time-window fields. "from" may alias "to".
    bool Decode(BitReader &reader, const DeltaState &from, DeltaState &to, std::size_t bufferSize,
        double serverTime) const;

private:
    std::string m_name;
    std::vector<DeltaField> m_fields;
};

// Reads the field definitions of an svc_deltadescription message.
bool ReadDeltaDescription(BitReader &reader, const std::string &name, DeltaDescription &description);

// Typed lookups on a decoded state; a field missing from the description or
// the state reads as the fallback or an empty string.
class DeltaView {
public:
    DeltaView(const DeltaDescription *description, const DeltaState *state)
        : m_description(description), m_state(state) {
    }

    double Number(const char *name, double fallback = 0.0) const;
    std::string String(const char *name) const;

private:
    const DeltaDescription *m_description;
    const DeltaState *m_state;
};

// Reads a field of the given type from a state; used by DeltaView.
double ReadDeltaNumber(const DeltaField &field, const DeltaState &state, double fallback);

} // namespace cse::botbrain::demo
