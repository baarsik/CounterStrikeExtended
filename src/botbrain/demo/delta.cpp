#include "delta.h"

#include <cmath>
#include <cstring>
#include <utility>

namespace cse::botbrain::demo {

namespace {

// Multipliers within this distance of one are not applied, as in the engine.
constexpr float UnitMultiplierLow = 0.9999f;
constexpr float UnitMultiplierHigh = 1.0001f;
constexpr int MaskCountBits = 3;
constexpr int MaskByteBits = 8;
constexpr std::size_t MaxMaskBytes = 8;
constexpr int MaxFieldBits = 32;
constexpr int TimeWindow8Bits = 8;
constexpr double TimeWindow8Scale = 100.0;
constexpr int FieldCountBits = 16;
constexpr int StringCharacterBits = 8;

// Layout of the meta description's own decode buffer; any layout works as
// long as the fields do not overlap.
constexpr int MetaNameBytes = 32;
constexpr int MetaTypeOffset = 0;
constexpr int MetaNameOffset = MetaTypeOffset + 4;
constexpr int MetaOffsetOffset = MetaNameOffset + MetaNameBytes;
constexpr int MetaSizeOffset = MetaOffsetOffset + 4;
constexpr int MetaBitsOffset = MetaSizeOffset + 4;
constexpr int MetaPremultiplyOffset = MetaBitsOffset + 4;
constexpr int MetaPostmultiplyOffset = MetaPremultiplyOffset + 4;
constexpr std::size_t MetaBufferBytes = MetaPostmultiplyOffset + 4;
// The meta description sends premultiply and postmultiply scaled by this.
constexpr float MetaMultiplierScale = 4000.0f;

bool IsUnit(float multiplier) {
    return multiplier >= UnitMultiplierLow && multiplier <= UnitMultiplierHigh;
}

// Float-to-integer truncation without undefined behavior for values out of range.
std::int64_t Truncate(double value) {
    constexpr double Limit = 9.0e18;
    if (!(value > -Limit && value < Limit)) {
        return 0;
    }

    return static_cast<std::int64_t>(value);
}

template <typename T>
void Store(DeltaState &state, int offset, T value) {
    std::memcpy(state.data() + offset, &value, sizeof(value));
}

template <typename T>
T Load(const DeltaState &state, int offset) {
    T value {};
    std::memcpy(&value, state.data() + offset, sizeof(value));
    return value;
}

std::size_t ScalarBytes(std::uint32_t type) {
    switch (type) {
    case DeltaByte:
        return sizeof(std::uint8_t);
    case DeltaShort:
        return sizeof(std::uint16_t);
    case DeltaFloat:
    case DeltaInteger:
    case DeltaAngle:
    case DeltaTimeWindow8:
    case DeltaTimeWindowBig:
        return sizeof(std::uint32_t);
    default:
        return 0;
    }
}

template <typename T>
T ApplyMultipliers(T value, const DeltaField &field) {
    if (!IsUnit(field.premultiply)) {
        value = static_cast<T>(Truncate(static_cast<float>(value) / field.premultiply));
    }

    if (!IsUnit(field.postmultiply)) {
        value = static_cast<T>(Truncate(static_cast<float>(value) * field.postmultiply));
    }

    return value;
}

// Reads a sent field into state. Returns false for a type the engine cannot parse.
bool ReadField(BitReader &reader, const DeltaField &field, DeltaState &state, std::size_t bufferSize,
    double serverTime) {
    const bool isSigned = (field.type & DeltaSigned) != 0;
    const std::uint32_t type = field.type & ~static_cast<std::uint32_t>(DeltaSigned);
    const std::size_t offset = static_cast<std::size_t>(field.offset);
    const bool scalarFits = offset + ScalarBytes(type) <= bufferSize;

    switch (type) {
    case DeltaByte:
        if (isSigned) {
            const auto value = static_cast<std::int8_t>(reader.ReadSignedBits(field.bits));
            Store(state, field.offset, ApplyMultipliers(value, field));
        } else {
            const auto value = static_cast<std::uint8_t>(reader.ReadBits(field.bits));
            Store(state, field.offset, ApplyMultipliers(value, field));
        }

        return true;

    case DeltaShort:
        if (!scalarFits) {
            return true;
        }

        if (isSigned) {
            const auto value = static_cast<std::int16_t>(reader.ReadSignedBits(field.bits));
            Store(state, field.offset, ApplyMultipliers(value, field));
        } else {
            const auto value = static_cast<std::uint16_t>(reader.ReadBits(field.bits));
            Store(state, field.offset, ApplyMultipliers(value, field));
        }

        return true;

    case DeltaFloat: {
        if (!scalarFits) {
            return true;
        }

        float value = isSigned ? static_cast<float>(reader.ReadSignedBits(field.bits))
                               : static_cast<float>(reader.ReadBits(field.bits));
        if (!IsUnit(field.premultiply)) {
            value /= field.premultiply;
        }

        if (!IsUnit(field.postmultiply)) {
            value *= field.postmultiply;
        }

        Store(state, field.offset, value);
        return true;
    }

    case DeltaInteger:
        if (!scalarFits) {
            return true;
        }

        // The engine scales signed fields as unsigned and unsigned fields as
        // signed; keep its arithmetic.
        if (isSigned) {
            const auto value = static_cast<std::uint32_t>(reader.ReadSignedBits(field.bits));
            Store(state, field.offset, ApplyMultipliers(value, field));
        } else {
            const auto value = static_cast<std::int32_t>(reader.ReadBits(field.bits));
            Store(state, field.offset, ApplyMultipliers(value, field));
        }

        return true;

    case DeltaAngle:
        if (scalarFits) {
            Store(state, field.offset, reader.ReadAngle(field.bits));
        }

        return true;

    case DeltaTimeWindow8:
        if (scalarFits) {
            const std::int32_t difference = reader.ReadSignedBits(TimeWindow8Bits);
            const auto base = static_cast<std::int32_t>(Truncate(serverTime * TimeWindow8Scale));
            const float value = (static_cast<float>(base) - static_cast<float>(difference))
                / static_cast<float>(TimeWindow8Scale);
            Store(state, field.offset, value);
        }

        return true;

    case DeltaTimeWindowBig:
        if (scalarFits) {
            const std::int32_t difference = reader.ReadSignedBits(field.bits);
            float value = static_cast<float>(field.premultiply * serverTime) - static_cast<float>(difference);
            if (!IsUnit(field.premultiply)) {
                value /= field.premultiply;
            }

            Store(state, field.offset, value);
        }

        return true;

    case DeltaString: {
        std::size_t copied = 0;
        bool ended = false;
        while (copied + offset < bufferSize && !reader.Overflowed()) {
            const auto character = static_cast<std::uint8_t>(reader.ReadBits(StringCharacterBits));
            state[offset + copied] = character;
            copied++;
            if (character == 0) {
                ended = true;
                break;
            }
        }

        if (!ended && copied > 0) {
            state[offset + copied - 1] = 0;
        }

        return true;
    }

    default:
        return false;
    }
}

void CopyField(const DeltaField &field, const DeltaState &from, DeltaState &to, std::size_t bufferSize) {
    const std::uint32_t type = field.type & ~static_cast<std::uint32_t>(DeltaSigned);
    const std::size_t offset = static_cast<std::size_t>(field.offset);
    if (type == DeltaString) {
        for (std::size_t index = offset; index < bufferSize; index++) {
            to[index] = from[index];
            if (from[index] == 0) {
                break;
            }
        }

        return;
    }

    const std::size_t bytes = ScalarBytes(type);
    if (bytes != 0 && offset + bytes <= bufferSize) {
        std::memcpy(to.data() + offset, from.data() + offset, bytes);
    }
}

} // namespace

DeltaDescription::DeltaDescription(std::string name, std::vector<DeltaField> fields)
    : m_name(std::move(name)), m_fields(std::move(fields)) {
}

const DeltaDescription &DeltaDescription::Meta() {
    constexpr int TypeBits = 32;
    constexpr int OffsetBits = 16;
    constexpr int SmallBits = 8;
    constexpr int MultiplierBits = 32;
    constexpr int ScalarSize = 4;

    static const DeltaDescription meta("delta_description_t", {
        { "fieldType", DeltaInteger, TypeBits, 1.0f, 1.0f, MetaTypeOffset, ScalarSize },
        { "fieldName", DeltaString, 1, 1.0f, 1.0f, MetaNameOffset, MetaNameBytes },
        { "fieldOffset", DeltaInteger, OffsetBits, 1.0f, 1.0f, MetaOffsetOffset, ScalarSize },
        { "fieldSize", DeltaInteger, SmallBits, 1.0f, 1.0f, MetaSizeOffset, ScalarSize },
        { "significant_bits", DeltaInteger, SmallBits, 1.0f, 1.0f, MetaBitsOffset, ScalarSize },
        { "premultiply", DeltaFloat, MultiplierBits, MetaMultiplierScale, 1.0f, MetaPremultiplyOffset, ScalarSize },
        { "postmultiply", DeltaFloat, MultiplierBits, MetaMultiplierScale, 1.0f, MetaPostmultiplyOffset,
            ScalarSize },
    });
    return meta;
}

const DeltaField *DeltaDescription::Find(const std::string &name) const {
    for (const DeltaField &field : m_fields) {
        if (field.name == name) {
            return &field;
        }
    }

    return nullptr;
}

bool DeltaDescription::Decode(BitReader &reader, const DeltaState &from, DeltaState &to, std::size_t bufferSize,
    double serverTime) const {
    // Work on a copy so that from may alias to.
    DeltaState source = from;
    source.resize(bufferSize, 0);
    to.assign(bufferSize, 0);

    std::uint8_t mask[MaxMaskBytes] {};
    const std::uint32_t maskBytes = reader.ReadBits(MaskCountBits);
    for (std::uint32_t index = 0; index < maskBytes; index++) {
        mask[index] = static_cast<std::uint8_t>(reader.ReadBits(MaskByteBits));
    }

    const std::size_t addressable = MaxMaskBytes * MaskByteBits;
    for (std::size_t index = 0; index < m_fields.size(); index++) {
        const DeltaField &field = m_fields[index];
        if (field.offset < 0 || static_cast<std::size_t>(field.offset) >= bufferSize) {
            continue;
        }

        const bool sent = index < addressable && ((mask[index / MaskByteBits] >> (index % MaskByteBits)) & 1u) != 0;
        if (!sent) {
            CopyField(field, source, to, bufferSize);
            continue;
        }

        if (field.bits < 0 || field.bits > MaxFieldBits) {
            return false;
        }

        if (!ReadField(reader, field, to, bufferSize, serverTime)) {
            return false;
        }
    }

    return !reader.Overflowed();
}

bool ReadDeltaDescription(BitReader &reader, const std::string &name, DeltaDescription &description) {
    const DeltaDescription &meta = DeltaDescription::Meta();
    const std::uint32_t count = reader.ReadBits(FieldCountBits);
    const DeltaState empty(MetaBufferBytes, 0);

    std::vector<DeltaField> fields;
    fields.reserve(count);
    for (std::uint32_t index = 0; index < count; index++) {
        DeltaState state;
        if (!meta.Decode(reader, empty, state, MetaBufferBytes, 0.0)) {
            return false;
        }

        DeltaField field;
        field.type = Load<std::uint32_t>(state, MetaTypeOffset);
        field.name.assign(reinterpret_cast<const char *>(state.data() + MetaNameOffset),
            strnlen(reinterpret_cast<const char *>(state.data() + MetaNameOffset), MetaNameBytes));
        field.offset = Load<std::int32_t>(state, MetaOffsetOffset);
        field.size = Load<std::int32_t>(state, MetaSizeOffset);
        field.bits = Load<std::int32_t>(state, MetaBitsOffset);
        field.premultiply = Load<float>(state, MetaPremultiplyOffset);
        field.postmultiply = Load<float>(state, MetaPostmultiplyOffset);
        fields.push_back(std::move(field));
    }

    description = DeltaDescription(name, std::move(fields));
    return !reader.Overflowed();
}

double ReadDeltaNumber(const DeltaField &field, const DeltaState &state, double fallback) {
    const bool isSigned = (field.type & DeltaSigned) != 0;
    const std::uint32_t type = field.type & ~static_cast<std::uint32_t>(DeltaSigned);
    const std::size_t bytes = ScalarBytes(type);
    if (bytes == 0 || field.offset < 0 || static_cast<std::size_t>(field.offset) + bytes > state.size()) {
        return fallback;
    }

    switch (type) {
    case DeltaByte:
        return isSigned ? static_cast<double>(Load<std::int8_t>(state, field.offset))
                        : static_cast<double>(Load<std::uint8_t>(state, field.offset));
    case DeltaShort:
        return isSigned ? static_cast<double>(Load<std::int16_t>(state, field.offset))
                        : static_cast<double>(Load<std::uint16_t>(state, field.offset));
    case DeltaInteger:
        // Each branch converts on its own: a common type would read negative
        // values as large unsigned ones.
        return isSigned ? static_cast<double>(Load<std::int32_t>(state, field.offset))
                        : static_cast<double>(Load<std::uint32_t>(state, field.offset));
    default:
        return Load<float>(state, field.offset);
    }
}

double DeltaView::Number(const char *name, double fallback) const {
    if (m_description == nullptr || m_state == nullptr) {
        return fallback;
    }

    const DeltaField *field = m_description->Find(name);
    return field == nullptr ? fallback : ReadDeltaNumber(*field, *m_state, fallback);
}

std::string DeltaView::String(const char *name) const {
    if (m_description == nullptr || m_state == nullptr) {
        return std::string();
    }

    const DeltaField *field = m_description->Find(name);
    if (field == nullptr || field->offset < 0 || static_cast<std::size_t>(field->offset) >= m_state->size()) {
        return std::string();
    }

    const auto *begin = reinterpret_cast<const char *>(m_state->data() + field->offset);
    return std::string(begin, strnlen(begin, m_state->size() - static_cast<std::size_t>(field->offset)));
}

} // namespace cse::botbrain::demo
