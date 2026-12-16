#include "cse_server_hud.h"

#include <cassert>
#include <string>

using namespace cse::hud;

namespace {

Message Roundtrip(const Bytes& bytes) {
    Message message;
    assert(Decode(bytes.data(), bytes.size(), message));
    return message;
}

bool Rejects(Bytes bytes) {
    Message message;
    return !Decode(bytes.data(), bytes.size(), message);
}

Element MakeText() {
    Element element;
    element.id = 70;
    element.type = ElementType::Text;
    element.anchor = Anchor::Top;
    element.flags = flag::AlignCenter | flag::FontLarge | flag::Shadow;
    element.x = -12;
    element.y = 48;
    element.width = 200;
    element.color = {255, 160, 0, 255};
    element.color2 = {0, 0, 0, 128};
    element.text = "Humans 3 : Zombies 5";
    return element;
}

} // namespace

int main() {
    const auto text = MakeText();
    auto message = Roundtrip(EncodeElement(text));
    assert(message.op == Op::Element);
    assert(message.element.id == 70 && message.element.type == ElementType::Text);
    assert(message.element.anchor == Anchor::Top && message.element.flags == text.flags);
    assert(message.element.x == -12 && message.element.y == 48 && message.element.width == 200);
    assert(message.element.color == text.color && message.element.color2 == text.color2);
    assert(message.element.text == text.text);

    auto longest = text;
    longest.text.assign(kMaxTextBytes, 'w');
    assert(EncodeElement(longest).size() <= kMaxMessageBytes);
    assert(Roundtrip(EncodeElement(longest)).element.text.size() == kMaxTextBytes);
    longest.text.push_back('w');
    assert(Rejects(EncodeElement(longest)));

    auto empty = text;
    empty.text.clear();
    assert(Rejects(EncodeElement(empty)));
    auto control = text;
    control.text = "line\nbreak";
    assert(Rejects(EncodeElement(control)));
    auto outOfRange = text;
    outOfRange.id = kMaxElements;
    assert(Rejects(EncodeElement(outOfRange)));
    outOfRange = text;
    outOfRange.x = kMaxCoordinate + 1;
    assert(Rejects(EncodeElement(outOfRange)));
    outOfRange = text;
    outOfRange.anchor = Anchor::Count;
    assert(Rejects(EncodeElement(outOfRange)));

    Element image;
    image.type = ElementType::Image;
    image.width = image.height = 32;
    image.text = "gfx/zombie/claw.webp";
    assert(Roundtrip(EncodeElement(image)).element.text == image.text);
    image.text = "cse/c4";
    assert(Roundtrip(EncodeElement(image)).element.text == image.text);
    for (const char* path : {"../hl.exe", "/etc/passwd", "gfx/a.exe", "GFX/a.webp", "gfx//a.webp", ".webp",
             "gfx/a..b/c.webp", "gfx\\a.webp", "cse/", "cse/C4", "http://x/a.webp"}) {
        image.text = path;
        assert(Rejects(EncodeElement(image)));
    }
    assert(IsImagePath("sprites/hud/x.tga") && !IsImagePath(std::string(kMaxPathBytes, 'a') + ".tga"));

    Element bar;
    bar.type = ElementType::Bar;
    bar.value = kFractionScale;
    assert(Roundtrip(EncodeElement(bar)).element.value == kFractionScale);
    bar.value = kFractionScale + 1;
    assert(Rejects(EncodeElement(bar)));
    bar.value = -1;
    assert(Rejects(EncodeElement(bar)));

    Element avatar;
    avatar.type = ElementType::Avatar;
    avatar.value = 32;
    assert(Roundtrip(EncodeElement(avatar)).element.value == 32);
    avatar.value = 0;
    assert(Rejects(EncodeElement(avatar)));
    avatar.value = 33;
    assert(Rejects(EncodeElement(avatar)));

    Element roster;
    roster.type = ElementType::Roster;
    roster.width = 24;
    roster.height = 5;
    roster.value = static_cast<int>(Team::CounterTerrorist);
    assert(Roundtrip(EncodeElement(roster)).element.height == 5);
    roster.value = 3;
    assert(Rejects(EncodeElement(roster)));
    roster.flags = flag::PlayerMask;
    roster.value = static_cast<std::int32_t>(0x80000001u);
    assert(static_cast<std::uint32_t>(Roundtrip(EncodeElement(roster)).element.value) == 0x80000001u);
    roster.height = 0;
    assert(Rejects(EncodeElement(roster)));
    roster.height = kMaxRosterSlots + 1;
    assert(Rejects(EncodeElement(roster)));

    Element timer;
    timer.type = ElementType::Timer;
    timer.value = 4500;
    assert(Roundtrip(EncodeElement(timer)).element.value == 4500);
    timer.text = "x";
    assert(Rejects(EncodeElement(timer)));

    message = Roundtrip(EncodeRemove(127));
    assert(message.op == Op::Remove && message.id == 127);
    assert(Rejects(EncodeRemove(128)));
    assert(Roundtrip(EncodeClear()).op == Op::Clear);

    BarState state;
    state.mode = BarMode::Show;
    state.timer = TimerMode::Text;
    state.timerText = "WARMUP";
    message = Roundtrip(EncodeBar(state));
    assert(message.bar.mode == BarMode::Show && message.bar.timer == TimerMode::Text);
    assert(message.bar.timerText == "WARMUP");
    state.timerText.assign(kMaxTimerTextBytes + 1, 'x');
    assert(Rejects(EncodeBar(state)));
    state.timerText.clear();
    state.mode = BarMode::Count;
    assert(Rejects(EncodeBar(state)));

    SideState side;
    side.side = Side::Right;
    side.team = Team::Terrorist;
    side.fields = field::Label | field::Score | field::Icon;
    side.score = -3;
    side.label = "ZOMBIES";
    side.icon = "cse/skull";
    message = Roundtrip(EncodeSide(side));
    assert(message.side.side == Side::Right && message.side.team == Team::Terrorist);
    assert(message.side.score == -3 && message.side.label == "ZOMBIES" && message.side.icon == "cse/skull");
    side.fields = 0x40;
    assert(Rejects(EncodeSide(side)));
    side.fields = field::Alive;
    side.alive = kMaxPlayers + 1;
    assert(Rejects(EncodeSide(side)));
    side.alive = 0;
    side.icon = "../x.webp";
    assert(Rejects(EncodeSide(side)));

    BombState bomb;
    bomb.planted = true;
    bomb.left = 3500;
    bomb.defuser = 7;
    bomb.defuseLeft = 250;
    bomb.defuseLength = 5;
    message = Roundtrip(EncodeBomb(bomb));
    assert(message.bomb.planted && message.bomb.left == 3500 && message.bomb.defuser == 7);
    assert(message.bomb.defuseLeft == 250 && message.bomb.defuseLength == 5);
    bomb.defuser = kMaxPlayers + 1;
    assert(Rejects(EncodeBomb(bomb)));

    auto trailing = EncodeClear();
    trailing.push_back(0);
    assert(Rejects(trailing));
    assert(Rejects({}));
    assert(Rejects({0}));
    assert(Rejects({static_cast<std::uint8_t>(Op::Bomb) + 1}));
    auto truncated = EncodeElement(text);
    truncated.pop_back();
    assert(Rejects(truncated));

    assert(CleanText("a\tb", kMaxTextBytes) == "a b");
    // "Dobrý" ends in a two-byte character; cutting inside it drops the whole character.
    assert(CleanText("Dobr\xC3\xBD", 5) == "Dobr");
    assert(CleanText("Dobr\xC3\xBD", 6) == "Dobr\xC3\xBD");
    return 0;
}
