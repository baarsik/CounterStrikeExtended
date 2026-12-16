#include "cse_server_hud.h"

#include <algorithm>
#include <cstring>

namespace cse::hud {
namespace {

constexpr std::uint8_t kFirstControlCharacter = 0x20;
constexpr std::uint8_t kDeleteCharacter = 0x7f;
constexpr std::uint8_t kUtf8ContinuationMask = 0xc0;
constexpr std::uint8_t kUtf8Continuation = 0x80;
constexpr std::uint8_t kBitsPerByte = 8;

class Writer {
public:
    explicit Writer(Op op) {
        Byte(static_cast<std::uint8_t>(op));
    }

    void Byte(std::uint8_t value) {
        bytes_.push_back(value);
    }

    void Short(std::uint16_t value) {
        Byte(static_cast<std::uint8_t>(value));
        Byte(static_cast<std::uint8_t>(value >> kBitsPerByte));
    }

    void Long(std::uint32_t value) {
        for (unsigned i = 0; i < sizeof(value); ++i) {
            Byte(static_cast<std::uint8_t>(value >> (kBitsPerByte * i)));
        }
    }

    void Paint(const Color& color) {
        Byte(color.r);
        Byte(color.g);
        Byte(color.b);
        Byte(color.a);
    }

    void String(std::string_view text) {
        bytes_.insert(bytes_.end(), text.begin(), text.end());
        Byte(0);
    }

    Bytes Take() {
        return std::move(bytes_);
    }

private:
    Bytes bytes_;
};

class Reader {
public:
    Reader(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {
    }

    bool Byte(std::uint8_t& value) {
        if (position_ >= size_) {
            return false;
        }
        value = data_[position_++];
        return true;
    }

    bool Short(std::uint16_t& value) {
        std::uint8_t low = 0;
        std::uint8_t high = 0;
        if (!Byte(low) || !Byte(high)) {
            return false;
        }
        value = static_cast<std::uint16_t>(low | (high << kBitsPerByte));
        return true;
    }

    bool Signed(std::int16_t& value) {
        std::uint16_t raw = 0;
        if (!Short(raw)) {
            return false;
        }
        value = static_cast<std::int16_t>(raw);
        return true;
    }

    bool Long(std::int32_t& value) {
        std::uint32_t raw = 0;
        for (unsigned i = 0; i < sizeof(raw); ++i) {
            std::uint8_t part = 0;
            if (!Byte(part)) {
                return false;
            }
            raw |= static_cast<std::uint32_t>(part) << (kBitsPerByte * i);
        }
        value = static_cast<std::int32_t>(raw);
        return true;
    }

    bool Paint(Color& color) {
        return Byte(color.r) && Byte(color.g) && Byte(color.b) && Byte(color.a);
    }

    bool String(std::string& text, std::size_t limit) {
        const auto* begin = data_ + position_;
        const auto* end = data_ + size_;
        const auto* terminator = std::find(begin, end, std::uint8_t{0});
        if (terminator == end) {
            return false;
        }
        text.assign(reinterpret_cast<const char*>(begin), static_cast<std::size_t>(terminator - begin));
        position_ += text.size() + 1;
        return IsText(text, limit);
    }

    bool Finished() const {
        return position_ == size_;
    }

private:
    const std::uint8_t* data_;
    std::size_t size_;
    std::size_t position_{};
};

bool IsCoordinate(int value) {
    return value >= -kMaxCoordinate && value <= kMaxCoordinate;
}

bool IsSize(unsigned value) {
    return value <= static_cast<unsigned>(kMaxCoordinate);
}

bool IsTeam(std::int32_t value) {
    return value == static_cast<std::int32_t>(Team::Terrorist) ||
        value == static_cast<std::int32_t>(Team::CounterTerrorist);
}

bool ValidElement(const Element& element) {
    if (element.id >= kMaxElements || element.type >= ElementType::Count || element.anchor >= Anchor::Count ||
        !IsCoordinate(element.x) || !IsCoordinate(element.y) || !IsSize(element.width) ||
        !IsSize(element.height)) {
        return false;
    }
    switch (element.type) {
        case ElementType::Text:
            return !element.text.empty();
        case ElementType::Image:
            return IsImagePath(element.text);
        case ElementType::Bar:
            return element.text.empty() && element.value >= 0 && element.value <= kFractionScale;
        case ElementType::Timer:
            return element.text.empty() && element.value >= 0;
        case ElementType::Avatar:
            return element.text.empty() && element.value >= 1 && element.value <= static_cast<int>(kMaxPlayers);
        case ElementType::Roster:
            if (!element.text.empty() || element.height < 1 || element.height > kMaxRosterSlots) {
                return false;
            }
            return (element.flags & flag::PlayerMask) != 0 || IsTeam(element.value);
        case ElementType::Panel:
            return element.text.empty();
        case ElementType::Count:
            break;
    }
    return false;
}

bool ValidSide(const SideState& side) {
    if (side.side >= Side::Count || side.team > Team::CounterTerrorist || (side.fields & ~field::All) != 0) {
        return false;
    }
    if (side.alive > kMaxPlayers || side.total > kMaxPlayers) {
        return false;
    }
    return side.icon.empty() || IsImagePath(side.icon);
}

bool IsLowerAlnum(char character) {
    return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9');
}

bool EndsWith(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

Bytes EncodeElement(const Element& element) {
    Writer writer(Op::Element);
    writer.Byte(element.id);
    writer.Byte(static_cast<std::uint8_t>(element.type));
    writer.Byte(static_cast<std::uint8_t>(element.anchor));
    writer.Short(element.flags);
    writer.Short(static_cast<std::uint16_t>(element.x));
    writer.Short(static_cast<std::uint16_t>(element.y));
    writer.Short(element.width);
    writer.Short(element.height);
    writer.Paint(element.color);
    writer.Paint(element.color2);
    writer.Long(static_cast<std::uint32_t>(element.value));
    writer.String(element.text);
    return writer.Take();
}

Bytes EncodeRemove(std::uint8_t id) {
    Writer writer(Op::Remove);
    writer.Byte(id);
    return writer.Take();
}

Bytes EncodeClear() {
    return Writer(Op::Clear).Take();
}

Bytes EncodeBar(const BarState& bar) {
    Writer writer(Op::Bar);
    writer.Byte(static_cast<std::uint8_t>(bar.mode));
    writer.Byte(static_cast<std::uint8_t>(bar.timer));
    writer.Long(static_cast<std::uint32_t>(bar.timerValue));
    writer.String(bar.timerText);
    return writer.Take();
}

Bytes EncodeSide(const SideState& side) {
    Writer writer(Op::BarSide);
    writer.Byte(static_cast<std::uint8_t>(side.side));
    writer.Byte(static_cast<std::uint8_t>(side.team));
    writer.Byte(side.fields);
    writer.Paint(side.color);
    writer.Short(static_cast<std::uint16_t>(side.score));
    writer.Byte(side.alive);
    writer.Byte(side.total);
    writer.String(side.label);
    writer.String(side.icon);
    return writer.Take();
}

Bytes EncodeBomb(const BombState& bomb) {
    Writer writer(Op::Bomb);
    writer.Byte(bomb.planted ? 1 : 0);
    writer.Short(bomb.left);
    writer.Byte(bomb.defuser);
    writer.Short(bomb.defuseLeft);
    writer.Byte(bomb.defuseLength);
    return writer.Take();
}

bool Decode(const std::uint8_t* data, std::size_t size, Message& message) {
    if (!data || size == 0 || size > kMaxMessageBytes) {
        return false;
    }
    Reader reader(data, size);
    std::uint8_t op = 0;
    reader.Byte(op);
    message.op = static_cast<Op>(op);
    switch (message.op) {
        case Op::Element: {
            auto& element = message.element;
            std::uint8_t type = 0;
            std::uint8_t anchor = 0;
            if (!reader.Byte(element.id) || !reader.Byte(type) || !reader.Byte(anchor) ||
                !reader.Short(element.flags) || !reader.Signed(element.x) || !reader.Signed(element.y) ||
                !reader.Short(element.width) || !reader.Short(element.height) || !reader.Paint(element.color) ||
                !reader.Paint(element.color2) || !reader.Long(element.value)) {
                return false;
            }
            element.type = static_cast<ElementType>(type);
            element.anchor = static_cast<Anchor>(anchor);
            const auto limit = element.type == ElementType::Image ? kMaxPathBytes : kMaxTextBytes;
            if (!reader.String(element.text, limit) || !reader.Finished()) {
                return false;
            }
            return ValidElement(element);
        }
        case Op::Remove:
            return reader.Byte(message.id) && reader.Finished() && message.id < kMaxElements;
        case Op::Clear:
            return reader.Finished();
        case Op::Bar: {
            auto& bar = message.bar;
            std::uint8_t mode = 0;
            std::uint8_t timer = 0;
            if (!reader.Byte(mode) || !reader.Byte(timer) || !reader.Long(bar.timerValue) ||
                !reader.String(bar.timerText, kMaxTimerTextBytes) || !reader.Finished()) {
                return false;
            }
            bar.mode = static_cast<BarMode>(mode);
            bar.timer = static_cast<TimerMode>(timer);
            return bar.mode < BarMode::Count && bar.timer < TimerMode::Count && bar.timerValue >= 0;
        }
        case Op::BarSide: {
            auto& side = message.side;
            std::uint8_t which = 0;
            std::uint8_t team = 0;
            if (!reader.Byte(which) || !reader.Byte(team) || !reader.Byte(side.fields) || !reader.Paint(side.color) ||
                !reader.Signed(side.score) || !reader.Byte(side.alive) || !reader.Byte(side.total) ||
                !reader.String(side.label, kMaxLabelBytes) || !reader.String(side.icon, kMaxPathBytes) ||
                !reader.Finished()) {
                return false;
            }
            side.side = static_cast<Side>(which);
            side.team = static_cast<Team>(team);
            return ValidSide(side);
        }
        case Op::Bomb: {
            auto& bomb = message.bomb;
            std::uint8_t planted = 0;
            if (!reader.Byte(planted) || !reader.Short(bomb.left) || !reader.Byte(bomb.defuser) ||
                !reader.Short(bomb.defuseLeft) || !reader.Byte(bomb.defuseLength) || !reader.Finished()) {
                return false;
            }
            bomb.planted = planted != 0;
            return planted <= 1 && bomb.defuser <= kMaxPlayers;
        }
    }
    return false;
}

bool IsBuiltinImage(std::string_view path) {
    const std::string_view prefix(kBuiltinPrefix);
    if (path.size() <= prefix.size() || path.size() > kMaxPathBytes || path.substr(0, prefix.size()) != prefix) {
        return false;
    }
    const auto name = path.substr(prefix.size());
    return std::all_of(name.begin(), name.end(), [](char character) {
        return IsLowerAlnum(character) || character == '_';
    });
}

bool IsImagePath(std::string_view path) {
    if (IsBuiltinImage(path)) {
        return true;
    }
    if (path.empty() || path.size() > kMaxPathBytes || path.front() == '/' || path.front() == '.' ||
        path.find("..") != std::string_view::npos || path.find("//") != std::string_view::npos) {
        return false;
    }
    if (!std::all_of(path.begin(), path.end(), [](char character) {
            return IsLowerAlnum(character) || character == '_' || character == '-' || character == '.' ||
                character == '/';
        })) {
        return false;
    }
    constexpr std::string_view webp = ".webp";
    constexpr std::string_view tga = ".tga";
    return (EndsWith(path, webp) && path.size() > webp.size()) || (EndsWith(path, tga) && path.size() > tga.size());
}

bool IsText(std::string_view text, std::size_t limit) {
    if (text.size() > limit) {
        return false;
    }
    return std::none_of(text.begin(), text.end(), [](char character) {
        const auto byte = static_cast<std::uint8_t>(character);
        return byte < kFirstControlCharacter || byte == kDeleteCharacter;
    });
}

std::string CleanText(std::string_view text, std::size_t limit) {
    if (text.size() > limit) {
        auto cut = limit;
        // Back up to the first byte of a character so a multibyte sequence is not split.
        while (cut > 0 && (static_cast<std::uint8_t>(text[cut]) & kUtf8ContinuationMask) == kUtf8Continuation) {
            --cut;
        }
        text = text.substr(0, cut);
    }
    std::string clean(text);
    for (auto& character : clean) {
        const auto byte = static_cast<std::uint8_t>(character);
        if (byte < kFirstControlCharacter || byte == kDeleteCharacter) {
            character = ' ';
        }
    }
    return clean;
}

} // namespace cse::hud
