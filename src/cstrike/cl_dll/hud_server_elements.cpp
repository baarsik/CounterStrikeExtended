#include "hud.h"
#include "cl_util.h"
#include "hud_glass.h"
#include "hud_images.h"
#include "hud_text.h"
#include "../../common/net_api.h"
#include "nextclient/hud/NativeRadar.h"
#include "vgui/ILocalize.h"
#include "vgui/ISurface.h"
#include "../public/game_controls/iviewport.h"
#include "../../vgui2/controls/controls.h"
#include "../../vgui2/controls/SmokedGlass.h"
#include "isteamfriends.h"
#include "isteamutils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

namespace hud = cse::hud;

constexpr int kFontAntialias = 0x010; // ISurface's antialiased glyph flag.
constexpr int kNormalWeight = 500;
constexpr int kBoldWeight = 700;
// Text heights in HUD units at hud_scale 1.
constexpr int kSmallTextHeight = 12;
constexpr int kNormalTextHeight = 15;
constexpr int kLargeTextHeight = 22;
// Built-in icons and images without a size draw at this many HUD units.
constexpr int kDefaultImageSize = 16;
constexpr int kDefaultAvatarSize = 24;
constexpr int kRosterGap = 2;
constexpr int kDeadAlpha = 80;
constexpr int kEmptySlotAlpha = 48;
constexpr int kOpaque = 255;
constexpr int kShadowAlpha = 200;
// Avatars are asked of Steam again at most this often while they download.
constexpr float kAvatarRetrySeconds = 1.0f;
constexpr int kAnchorColumns = 3;
// A timer sent again within this many seconds of its running time continues it instead of restarting it.
constexpr float kTimerResyncSeconds = 1.0f;
constexpr std::size_t kRgbaBytes = 4;
// The module honors one csehud_enable a second from each player, so changes are sent at least this far apart.
constexpr double kEnableCommandSpacing = 1.1;
constexpr std::size_t kEnableCommandBytes = 32;
constexpr char kPlayerIcon[] = "cse/player";
constexpr hud::Color kSlotColor{24, 24, 24, 160};

cvar_t* g_enabled;
float g_lastEnabled = -1.0f;
bool g_enableUnsent = false;
double g_nextEnableCommand = 0.0;

struct Fonts {
    vgui2::HFont smallText{};
    vgui2::HFont normal{};
    vgui2::HFont large{};
    int scale{};
};

Fonts g_fonts;
std::unordered_map<int, Fonts> g_fontsByScale;

vgui2::HFont MakeFont(int tall, int weight) {
    const vgui2::HFont font = vgui2::surface()->CreateFont();
    if (font && vgui2::surface()->AddGlyphSetToFont(font, "Arial", tall, weight, 0, 0, kFontAntialias, 0, 0)) {
        return font;
    }
    return 0;
}

// The surface keeps fonts until shutdown, so each HUD scale's fonts are made once and kept.
void PrepareFonts(int scale) {
    if (g_fonts.scale == scale) {
        return;
    }
    auto found = g_fontsByScale.find(scale);
    if (found == g_fontsByScale.end()) {
        Fonts fonts;
        fonts.smallText = MakeFont(kSmallTextHeight * scale, kNormalWeight);
        fonts.normal = MakeFont(kNormalTextHeight * scale, kNormalWeight);
        fonts.large = MakeFont(kLargeTextHeight * scale, kBoldWeight);
        fonts.scale = scale;
        found = g_fontsByScale.emplace(scale, fonts).first;
    }
    g_fonts = found->second;
}

vgui2::HFont FontFor(std::uint16_t flags) {
    switch (flags & hud::flag::FontMask) {
        case hud::flag::FontSmall:
            return g_fonts.smallText;
        case hud::flag::FontLarge:
        case hud::flag::FontNumbers:
            return g_fonts.large;
        default:
            return g_fonts.normal;
    }
}

std::wstring Widen(const std::string& text) {
    wchar_t buffer[hud::kMaxTextBytes + 1]{};
    vgui2::localize()->ConvertANSIToUnicode(text.c_str(), buffer, sizeof(buffer));
    return buffer;
}

using cse::hudtext::CharWidth;
using cse::hudtext::DrawText;
using cse::hudtext::TextTall;
using cse::hudtext::TextWidth;

// Cuts text that is wider than `limit` pixels, ending it with an ellipsis.
std::wstring Fit(vgui2::HFont font, std::wstring text, int limit) {
    if (limit <= 0 || TextWidth(font, text) <= limit) {
        return text;
    }
    // One pass over the characters: keep the longest start that still leaves room for the ellipsis.
    const std::wstring ellipsis = L"...";
    const int room = limit - TextWidth(font, ellipsis);
    int width = 0;
    std::size_t kept = 0;
    for (const wchar_t character : text) {
        width += CharWidth(font, character);
        if (width > room) {
            break;
        }
        ++kept;
    }
    text.resize(kept);
    return text + ellipsis;
}

bool LocalObserving() {
    const cl_entity_t* local = gEngfuncs.GetLocalPlayer();
    return g_iUser1 || gEngfuncs.IsSpectateOnly() || !local || g_PlayerExtraInfo[local->index].dead;
}

bool ValidPlayer(int player) {
    if (player < 1 || player > static_cast<int>(hud::kMaxPlayers)) {
        return false;
    }
    gEngfuncs.pfnGetPlayerInfo(player, &g_PlayerInfoList[player]);
    return g_PlayerInfoList[player].name && g_PlayerInfoList[player].name[0] && !g_PlayerInfoList[player].spectator;
}

// Steam avatars by player slot, uploaded to textures as Steam delivers them.
class Avatars {
public:
    int Texture(int player, float now) {
        Slot& slot = slots_[static_cast<std::size_t>(player)];
        const std::uint64_t steamId = g_PlayerInfoList[player].m_nSteamID;
        if (slot.steamId != steamId) {
            slot.steamId = steamId;
            slot.handle = 0;
            slot.loaded = false;
            slot.nextTry = 0.0f;
        }
        if (!steamId || !SteamFriends() || !SteamUtils()) {
            return 0;
        }
        if (!slot.loaded && now >= slot.nextTry) {
            slot.nextTry = now + kAvatarRetrySeconds;
            Load(slot);
        }
        return slot.loaded ? slot.texture : 0;
    }

    void Reset() {
        for (Slot& slot : slots_) {
            slot.steamId = 0;
            slot.loaded = false;
        }
    }

private:
    struct Slot {
        std::uint64_t steamId{};
        int handle{};
        int texture{};
        bool loaded{};
        float nextTry{};
    };

    static void Load(Slot& slot) {
        // Steam's uint64 is unsigned long long; std::uint64_t is unsigned long on LP64 Linux.
        const CSteamID steamId(static_cast<uint64>(slot.steamId));
        const int handle = SteamFriends()->GetMediumFriendAvatar(steamId);
        if (handle == 0) {
            // Unknown users have no avatar until Steam fetches their persona.
            SteamFriends()->RequestUserInformation(steamId, false);
            return;
        }
        if (handle < 0) {
            return;
        }
        std::uint32_t wide = 0;
        std::uint32_t tall = 0;
        if (!SteamUtils()->GetImageSize(handle, &wide, &tall) || !wide || !tall) {
            return;
        }
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(wide) * tall * kRgbaBytes);
        if (!SteamUtils()->GetImageRGBA(handle, rgba.data(), static_cast<int>(rgba.size()))) {
            return;
        }
        if (!slot.texture) {
            slot.texture = vgui2::surface()->CreateNewTextureID(true);
        }
        vgui2::surface()->DrawSetTextureRGBA(slot.texture, rgba.data(), static_cast<int>(wide),
            static_cast<int>(tall), true, true);
        slot.handle = handle;
        slot.loaded = true;
    }

    std::array<Slot, hud::kMaxPlayers + 1> slots_{};
};

Avatars g_avatars;

int __MsgFunc_CseHud(const char* name, int size, void* buffer) {
    return gHUD.m_serverElements.MsgFunc_CseHud(name, size, buffer);
}

struct Box {
    int x{};
    int y{};
    int wide{};
    int tall{};
};

// Places a box of the given size so the element's matching corner, edge midpoint or center sits on its anchor
// point moved by the element's offset. Offsets and sizes are HUD units; the box is in screen pixels.
Box Place(const hud::Element& element, int wide, int tall, int scale) {
    const int anchor = static_cast<int>(element.anchor);
    const int column = anchor % kAnchorColumns;
    const int row = anchor / kAnchorColumns;
    const int screenWide = gHUD.m_iScreenPixelWidth;
    const int screenTall = gHUD.m_iScreenPixelHeight;
    Box box;
    box.wide = wide;
    box.tall = tall;
    box.x = screenWide * column / 2 + element.x * scale - wide * column / 2;
    box.y = screenTall * row / 2 + element.y * scale - tall * row / 2;
    // Top and bottom anchors keep clear of the spectator bands; top ones move with the match bar, so rosters beside
    // the bar stay level with it.
    constexpr int kTopRow = 0;
    constexpr int kBottomRow = 2;
    if (row == kTopRow) {
        box.y += SpectatorTopInset();
    } else if (row == kBottomRow) {
        box.y -= SpectatorBottomInset();
    }
    return box;
}

void Outline(const Box& box, int thickness, hud::Color color) {
    gEngfuncs.pfnFillRGBABlend(box.x, box.y, box.wide, thickness, color.r, color.g, color.b, color.a);
    gEngfuncs.pfnFillRGBABlend(box.x, box.y + box.tall - thickness, box.wide, thickness, color.r, color.g, color.b,
        color.a);
    gEngfuncs.pfnFillRGBABlend(box.x, box.y, thickness, box.tall, color.r, color.g, color.b, color.a);
    gEngfuncs.pfnFillRGBABlend(box.x + box.wide - thickness, box.y, thickness, box.tall, color.r, color.g, color.b,
        color.a);
}

void DrawAvatar(int player, const Box& box, std::uint16_t flags, hud::Color outline, float now, int scale) {
    const bool dead = (flags & hud::flag::DimDead) && g_PlayerExtraInfo[player].dead;
    const int alpha = dead ? kDeadAlpha : kOpaque;
    const int texture = g_avatars.Texture(player, now);
    if (texture) {
        cse::hudimages::Texture avatar{texture, box.wide, box.tall};
        cse::hudimages::Draw(avatar, box.x, box.y, box.wide, box.tall, kOpaque, kOpaque, kOpaque, alpha, false);
    } else {
        // Bots and players without a Steam avatar get the player icon in their team's color.
        gEngfuncs.pfnFillRGBABlend(box.x, box.y, box.wide, box.tall, kSlotColor.r, kSlotColor.g, kSlotColor.b,
            kSlotColor.a);
        const auto color = cse::matchhud::TeamColor(g_PlayerExtraInfo[player].teamnumber);
        const auto icon = cse::hudimages::Find(kPlayerIcon, box.tall);
        cse::hudimages::Draw(icon, box.x, box.y, box.wide, box.tall, color.r, color.g, color.b, alpha, false);
    }
    if ((flags & hud::flag::Outline) && outline.a) {
        Outline(box, scale, outline);
    }
}

void DrawFill(const Box& box, float fraction, std::uint16_t flags, hud::Color color, hud::Color track) {
    fraction = (std::clamp)(fraction, 0.0f, 1.0f);
    if (track.a) {
        gEngfuncs.pfnFillRGBABlend(box.x, box.y, box.wide, box.tall, track.r, track.g, track.b, track.a);
    }
    const bool vertical = (flags & hud::flag::Vertical) != 0;
    const bool reverse = (flags & hud::flag::Reverse) != 0;
    Box fill = box;
    if (vertical) {
        fill.tall = static_cast<int>(std::lround(box.tall * fraction));
        // Vertical bars fill upwards; Reverse fills down from the top.
        fill.y = reverse ? box.y : box.y + box.tall - fill.tall;
    } else {
        fill.wide = static_cast<int>(std::lround(box.wide * fraction));
        fill.x = reverse ? box.x + box.wide - fill.wide : box.x;
    }
    gEngfuncs.pfnFillRGBABlend(fill.x, fill.y, fill.wide, fill.tall, color.r, color.g, color.b, color.a);
}

std::vector<int> RosterPlayers(const hud::Element& element) {
    std::vector<int> players;
    for (int player = 1; player <= static_cast<int>(hud::kMaxPlayers); ++player) {
        if (!ValidPlayer(player)) {
            continue;
        }
        if (element.flags & hud::flag::PlayerMask) {
            if (static_cast<std::uint32_t>(element.value) & (1u << (player - 1))) {
                players.push_back(player);
            }
        } else if (g_PlayerExtraInfo[player].teamnumber == element.value) {
            players.push_back(player);
        }
    }
    // Scoreboard order: frags, then fewer deaths, then slot.
    std::stable_sort(players.begin(), players.end(), [](int left, int right) {
        const auto& a = g_PlayerExtraInfo[left];
        const auto& b = g_PlayerExtraInfo[right];
        return a.frags != b.frags ? a.frags > b.frags : a.deaths < b.deaths;
    });
    if (players.size() > element.height) {
        players.resize(element.height);
    }
    return players;
}

} // namespace

int CHudServerElements::Init() {
    gHUD.AddHudElem(this);
    m_iFlags |= HUD_ACTIVE;
    // Servers may read this through a cvar query to learn whether the player accepts server HUD elements.
    g_enabled = CVAR_CREATE(hud::kEnableCvar, "1", FCVAR_ARCHIVE);
    gEngfuncs.pfnHookUserMsg(const_cast<char*>(hud::kUserMessage), __MsgFunc_CseHud);
    InitHUDData();
    return 1;
}

int CHudServerElements::VidInit() {
    // Fonts stay: the surface keeps them until shutdown, and PrepareFonts remakes them when the scale changes.
    g_avatars.Reset();
    return 1;
}

void CHudServerElements::InitHUDData() {
    Clear();
}

void CHudServerElements::Clear() {
    for (auto& element : m_elements) {
        element.reset();
    }
    gHUD.m_matchBar.ClearServerOverrides();
}

bool CHudServerElements::Enabled() const {
    return g_enabled && g_enabled->value != 0.0f;
}

int CHudServerElements::MsgFunc_CseHud(const char*, int size, void* buffer) {
    hud::Message message;
    if (!Enabled() || size <= 0 || !hud::Decode(static_cast<const std::uint8_t*>(buffer),
            static_cast<std::size_t>(size), message)) {
        return 1;
    }
    switch (message.op) {
        case hud::Op::Element: {
            Live live;
            live.element = std::move(message.element);
            live.received = gHUD.m_flTime;
            live.length = static_cast<float>(live.element.value) / hud::kCentiseconds;
            // A timer sent again to correct its time or style keeps the length it started with, so its bar keeps
            // draining instead of filling up again; a time that disagrees with the running one starts afresh.
            const auto& previous = m_elements[live.element.id];
            if (previous && previous->element.type == hud::ElementType::Timer &&
                live.element.type == hud::ElementType::Timer) {
                const float previousLeft = previous->length - (gHUD.m_flTime - previous->received);
                if (previous->length > live.length && std::abs(previousLeft - live.length) <= kTimerResyncSeconds) {
                    live.received = gHUD.m_flTime - (previous->length - live.length);
                    live.length = previous->length;
                }
            }
            m_elements[live.element.id] = std::move(live);
            break;
        }
        case hud::Op::Remove:
            m_elements[message.id].reset();
            break;
        case hud::Op::Clear:
            Clear();
            break;
        case hud::Op::Bar:
            gHUD.m_matchBar.SetServerBar(message.bar);
            break;
        case hud::Op::BarSide:
            gHUD.m_matchBar.SetServerSide(message.side);
            break;
        case hud::Op::Bomb:
            gHUD.m_matchBar.SetServerBomb(message.bomb);
            break;
    }
    return 1;
}

void CHudServerElements::Think() {
    if (g_enabled && g_enabled->value != g_lastEnabled) {
        const bool firstFrame = g_lastEnabled < 0.0f;
        g_lastEnabled = g_enabled->value;
        if (!Enabled()) {
            Clear();
        }
        g_enableUnsent = g_enableUnsent || !firstFrame;
    }
    const double now = gEngfuncs.GetAbsoluteTime();
    if (!g_enableUnsent || now < g_nextEnableCommand) {
        return;
    }
    g_enableUnsent = false;
    // Only a connected server hears the change; one connecting later reads the cvar itself.
    net_status_t status{};
    if (gEngfuncs.pNetAPI) {
        gEngfuncs.pNetAPI->Status(&status);
    }
    if (!status.connected) {
        return;
    }
    // A server without the module ignores the unknown command.
    char command[kEnableCommandBytes];
    snprintf(command, sizeof(command), "%s %d", hud::kEnableCommand, Enabled() ? 1 : 0);
    gEngfuncs.pfnServerCmd(command);
    g_nextEnableCommand = now + kEnableCommandSpacing;
}

int CHudServerElements::Draw(float time) {
    if (!Enabled()) {
        return 1;
    }
    const bool observing = LocalObserving();
    const int scale = gHUD.m_iCanvasScale;
    PrepareFonts(scale);
    CHudScreenPixels screen;
    // A server lays its text out with its panels and images, so the radar must not move the text alone.
    const bool passthrough = NativeRadar_SetHudTextPassthrough(true);
    for (const auto& live : m_elements) {
        if (!live || ((live->element.flags & hud::flag::HideWhenDead) && observing)) {
            continue;
        }
        DrawElement(*live, time, scale);
    }
    NativeRadar_SetHudTextPassthrough(passthrough);
    return 1;
}

void CHudServerElements::DrawElement(const Live& live, float time, int scale) {
    const hud::Element& element = live.element;
    const auto units = [scale](int value) {
        return value * scale;
    };
    switch (element.type) {
        case hud::ElementType::Panel: {
            const Box box = Place(element, units(element.width), units(element.height), scale);
            const cse::ui::BackdropRect rect{box.x, box.y, box.wide, box.tall};
            const bool outline = (element.flags & hud::flag::Outline) != 0;
            const cse::ui::Rgba edge = outline ? cse::ui::Rgba{element.color2.r, element.color2.g,
                element.color2.b, element.color2.a} : cse::ui::Edge;
            if ((element.flags & hud::flag::Glass) && DrawHudGlass(rect,
                    vgui2::smoked::Pixels(cse::ui::ControlRadius), edge)) {
                break;
            }
            gEngfuncs.pfnFillRGBABlend(box.x, box.y, box.wide, box.tall, element.color.r, element.color.g,
                element.color.b, element.color.a);
            if (outline) {
                Outline(box, scale, element.color2);
            }
            break;
        }
        case hud::ElementType::Text:
        case hud::ElementType::Timer: {
            std::wstring text;
            if (element.type == hud::ElementType::Text) {
                text = Widen(element.text);
            } else {
                const float left = live.length - (time - live.received);
                if (element.flags & hud::flag::TimerBar) {
                    const Box box = Place(element, units(element.width), units(element.height), scale);
                    DrawFill(box, live.length > 0.0f ? (std::max)(0.0f, left) / live.length : 0.0f, element.flags,
                        element.color, element.color2);
                    break;
                }
                text = Widen(cse::matchhud::FormatClock(left, (element.flags & hud::flag::Tenths) != 0));
            }
            const vgui2::HFont font = FontFor(element.flags);
            if (!font) {
                break;
            }
            const int textWide = TextWidth(font, text);
            const int tall = TextTall(font);
            const int boxWide = element.width ? units(element.width) : textWide;
            text = Fit(font, text, boxWide);
            const Box box = Place(element, boxWide, tall, scale);
            int align = element.flags & hud::flag::AlignMask;
            if (align == hud::flag::AlignAuto) {
                const int column = static_cast<int>(element.anchor) % kAnchorColumns;
                align = column == 0 ? hud::flag::AlignLeft : column == 1 ? hud::flag::AlignCenter
                    : hud::flag::AlignRight;
            }
            const int fitted = TextWidth(font, text);
            int x = box.x;
            if (align == hud::flag::AlignCenter) {
                x += (box.wide - fitted) / 2;
            } else if (align == hud::flag::AlignRight) {
                x += box.wide - fitted;
            }
            const bool additive = (element.flags & hud::flag::Additive) != 0;
            if (element.flags & hud::flag::Shadow) {
                DrawText(font, x + scale, box.y + scale, text, {0, 0, 0, kShadowAlpha}, false);
            }
            DrawText(font, x, box.y, text, element.color, additive);
            break;
        }
        case hud::ElementType::Image: {
            const int wide = units(element.width ? element.width : kDefaultImageSize);
            const int tall = units(element.height ? element.height : kDefaultImageSize);
            const Box box = Place(element, wide, tall, scale);
            const auto texture = cse::hudimages::Find(element.text, box.tall);
            cse::hudimages::Draw(texture, box.x, box.y, box.wide, box.tall, element.color.r, element.color.g,
                element.color.b, element.color.a, (element.flags & hud::flag::Additive) != 0);
            break;
        }
        case hud::ElementType::Bar: {
            const Box box = Place(element, units(element.width), units(element.height), scale);
            DrawFill(box, static_cast<float>(element.value) / hud::kFractionScale, element.flags, element.color,
                element.color2);
            break;
        }
        case hud::ElementType::Avatar: {
            if (!ValidPlayer(element.value)) {
                break;
            }
            const int size = units(element.width ? element.width : kDefaultAvatarSize);
            DrawAvatar(element.value, Place(element, size, size, scale), element.flags, element.color2, time, scale);
            break;
        }
        case hud::ElementType::Roster: {
            const int size = units(element.width ? element.width : kDefaultAvatarSize);
            const int slots = element.height;
            const bool vertical = (element.flags & hud::flag::Vertical) != 0;
            const bool names = (element.flags & hud::flag::Names) != 0;
            const int nameTall = names ? TextTall(g_fonts.smallText) : 0;
            const int step = size + units(kRosterGap) + (vertical ? nameTall : 0);
            const int wide = vertical ? size : slots * step - units(kRosterGap);
            const int tall = vertical ? slots * step - units(kRosterGap) : size + nameTall;
            const Box box = Place(element, wide, tall, scale);
            const auto players = RosterPlayers(element);
            for (int slot = 0; slot < slots; ++slot) {
                const int index = (element.flags & hud::flag::Reverse) ? slots - 1 - slot : slot;
                Box cell{box.x, box.y, size, size};
                if (vertical) {
                    cell.y += index * step;
                } else {
                    cell.x += index * step;
                }
                if (slot >= static_cast<int>(players.size())) {
                    gEngfuncs.pfnFillRGBABlend(cell.x, cell.y, cell.wide, cell.tall, kSlotColor.r, kSlotColor.g,
                        kSlotColor.b, kEmptySlotAlpha);
                    continue;
                }
                const int player = players[static_cast<std::size_t>(slot)];
                DrawAvatar(player, cell, element.flags, element.color2, time, scale);
                if (names && g_fonts.smallText) {
                    const std::wstring name = Fit(g_fonts.smallText, Widen(g_PlayerInfoList[player].name), cell.wide);
                    const int nameX = cell.x + (cell.wide - TextWidth(g_fonts.smallText, name)) / 2;
                    DrawText(g_fonts.smallText, nameX, cell.y + cell.tall, name, element.color, false);
                }
            }
            break;
        }
        case hud::ElementType::Count:
            break;
    }
}
