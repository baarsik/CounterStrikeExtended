#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Server HUD elements: the CseHud user message that the csextended AMXX module sends to clients that report
// cl_cse_server_hud 1. The module and the Counter-Strike client share this encoding.
namespace cse::hud {

inline constexpr char kUserMessage[] = "CseHud";
// The client cvar that the module queries to find capable clients; its value is 1 when they accept elements.
inline constexpr char kEnableCvar[] = "cl_cse_server_hud";
// The client command that reports a change of kEnableCvar to the module: "csehud_enable 0" or "1".
inline constexpr char kEnableCommand[] = "csehud_enable";

// GoldSrc limits variable-length user messages to 192 payload bytes.
inline constexpr std::size_t kMaxMessageBytes = 192;
// Element ids 0-63 belong to the broadcast layer and 64-127 to the player's own layer.
inline constexpr unsigned kElementsPerLayer = 64;
inline constexpr unsigned kMaxElements = 2 * kElementsPerLayer;
inline constexpr std::size_t kMaxTextBytes = 127;
inline constexpr std::size_t kMaxPathBytes = 63;
inline constexpr std::size_t kMaxLabelBytes = 31;
inline constexpr std::size_t kMaxTimerTextBytes = 15;
// Player indices on the wire; GoldSrc has at most 32 client slots.
inline constexpr unsigned kMaxPlayers = 32;
// Bar fractions are sent in ten-thousandths.
inline constexpr std::int32_t kFractionScale = 10000;
// Times are sent in hundredths of a second.
inline constexpr std::int32_t kCentiseconds = 100;
// Server-sent coordinates and sizes are HUD units; this bounds them to a little past a 4K screen.
inline constexpr int kMaxCoordinate = 4096;
// A roster shows at most this many players.
inline constexpr int kMaxRosterSlots = 32;
// Built-in client icons are named "cse/<name>" instead of a game path.
inline constexpr char kBuiltinPrefix[] = "cse/";

enum class Op : std::uint8_t { Element = 1, Remove, Clear, Bar, BarSide, Bomb };

enum class ElementType : std::uint8_t { Panel, Text, Image, Bar, Timer, Avatar, Roster, Count };

// A 3x3 grid of screen anchors. Each element's x and y offset it from its anchor, and the element's own
// matching corner, edge midpoint or center sits on the anchor point.
enum class Anchor : std::uint8_t {
    TopLeft,
    Top,
    TopRight,
    Left,
    Center,
    Right,
    BottomLeft,
    Bottom,
    BottomRight,
    Count
};

namespace flag {
// Text alignment within the element's width (bits 0-1); Auto follows the anchor's column.
inline constexpr std::uint16_t AlignMask = 0x0003;
inline constexpr std::uint16_t AlignAuto = 0x0000;
inline constexpr std::uint16_t AlignLeft = 0x0001;
inline constexpr std::uint16_t AlignCenter = 0x0002;
inline constexpr std::uint16_t AlignRight = 0x0003;
// Text and timer font (bits 2-3).
inline constexpr std::uint16_t FontMask = 0x000c;
inline constexpr std::uint16_t FontNormal = 0x0000;
inline constexpr std::uint16_t FontSmall = 0x0004;
inline constexpr std::uint16_t FontLarge = 0x0008;
// Numbers: the large font, set apart so a later client can draw it with the HUD's digit sprites.
inline constexpr std::uint16_t FontNumbers = 0x000c;
// Panel: Smoked Tactical Glass when that UI style is active, otherwise the plain fill.
inline constexpr std::uint16_t Glass = 0x0010;
// Panel and avatar: a one-unit outline in the second color.
inline constexpr std::uint16_t Outline = 0x0020;
// Image: add to the scene instead of blending, as HUD sprites do.
inline constexpr std::uint16_t Additive = 0x0040;
// Bar: fill from bottom to top; roster: stack slots vertically.
inline constexpr std::uint16_t Vertical = 0x0080;
// Bar: fill from the far end; roster: fill slots from the far end.
inline constexpr std::uint16_t Reverse = 0x0100;
// Avatar and roster: dim players who are dead.
inline constexpr std::uint16_t DimDead = 0x0200;
// Roster: write each player's name under the avatar.
inline constexpr std::uint16_t Names = 0x0400;
// Hide the element while the local player is dead or observing.
inline constexpr std::uint16_t HideWhenDead = 0x0800;
// Text and timer: a dark drop shadow.
inline constexpr std::uint16_t Shadow = 0x1000;
// Timer: seconds and tenths instead of minutes and seconds.
inline constexpr std::uint16_t Tenths = 0x2000;
// Timer: draw as a bar that drains over the time set with it.
inline constexpr std::uint16_t TimerBar = 0x4000;
// Roster: value is a mask of player indices (bit n - 1 for player n) instead of a team.
inline constexpr std::uint16_t PlayerMask = 0x8000;
} // namespace flag

struct Color {
    std::uint8_t r{};
    std::uint8_t g{};
    std::uint8_t b{};
    std::uint8_t a{};

    friend bool operator==(const Color& left, const Color& right) {
        return left.r == right.r && left.g == right.g && left.b == right.b && left.a == right.a;
    }
};

// Value by type: Bar, a fraction in kFractionScale units; Timer, centiseconds left when sent (with TimerBar,
// width and height size the bar and color2 is its track); Avatar, a player index; Roster, a Team value or a
// player mask, with width as the avatar size and height as the number of slots.
struct Element {
    std::uint8_t id{};
    ElementType type{};
    Anchor anchor{};
    std::uint16_t flags{};
    std::int16_t x{};
    std::int16_t y{};
    std::uint16_t width{};
    std::uint16_t height{};
    Color color{};
    Color color2{};
    std::int32_t value{};
    // Text for Text elements, an image path for Image elements, and empty for the other types.
    std::string text;
};

enum class Team : std::uint8_t { Auto, Terrorist, CounterTerrorist };

enum class BarMode : std::uint8_t { Auto, Show, Hide, Count };
enum class TimerMode : std::uint8_t { Auto, Hidden, Countdown, Text, Count };

// The built-in score bar's overall overrides.
struct BarState {
    BarMode mode{};
    TimerMode timer{};
    // Countdown: centiseconds left when sent.
    std::int32_t timerValue{};
    std::string timerText;
};

enum class Side : std::uint8_t { Left, Right, Count };

namespace field {
inline constexpr std::uint8_t Label = 0x01;
inline constexpr std::uint8_t Color = 0x02;
inline constexpr std::uint8_t Score = 0x04;
inline constexpr std::uint8_t Alive = 0x08;
inline constexpr std::uint8_t Total = 0x10;
inline constexpr std::uint8_t Icon = 0x20;
inline constexpr std::uint8_t All = 0x3f;
} // namespace field

// One side of the score bar. Fields not set in `fields` keep the client's own values.
struct SideState {
    Side side{};
    // The team the side shows; Auto keeps CT on the left and T on the right.
    Team team{};
    std::uint8_t fields{};
    Color color{};
    std::int16_t score{};
    std::uint8_t alive{};
    std::uint8_t total{};
    std::string label;
    std::string icon;
};

// The planted bomb as the server sees it.
struct BombState {
    bool planted{};
    // Centiseconds to the explosion when sent.
    std::uint16_t left{};
    // The defusing player's index, or zero.
    std::uint8_t defuser{};
    // Centiseconds left in the defuse when sent, and its full length in seconds.
    std::uint16_t defuseLeft{};
    std::uint8_t defuseLength{};
};

struct Message {
    Op op{};
    Element element;
    std::uint8_t id{};
    BarState bar;
    SideState side;
    BombState bomb;
};

using Bytes = std::vector<std::uint8_t>;

Bytes EncodeElement(const Element& element);
Bytes EncodeRemove(std::uint8_t id);
Bytes EncodeClear();
Bytes EncodeBar(const BarState& bar);
Bytes EncodeSide(const SideState& side);
Bytes EncodeBomb(const BombState& bomb);

// Decodes and validates one message; false leaves `message` unspecified.
bool Decode(const std::uint8_t* data, std::size_t size, Message& message);

// A relative game path of lowercase letters, digits, '_', '-', '.' and '/', without "..", ending in .webp or
// .tga, at most kMaxPathBytes; or a built-in icon name: "cse/" and lowercase letters, digits and '_'.
bool IsImagePath(std::string_view path);
bool IsBuiltinImage(std::string_view path);
// Text without control characters that fits `limit` bytes.
bool IsText(std::string_view text, std::size_t limit);
// Cuts text to `limit` bytes on a UTF-8 character boundary and replaces control characters with spaces.
std::string CleanText(std::string_view text, std::size_t limit);

} // namespace cse::hud
