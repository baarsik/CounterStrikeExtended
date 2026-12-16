#include "hud.h"
#include "cl_util.h"
#include "hud_glass.h"
#include "hud_images.h"
#include "hud_text.h"
#include "vgui/ILocalize.h"
#include "vgui/ISurface.h"
#include "../public/game_controls/iviewport.h"
#include "../../common/net_api.h"
#include "../../common/demo_api.h"
#include "../../vgui2/controls/controls.h"
#include "../../vgui2/controls/SmokedGlass.h"
#include "server_rules_query.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>

extern vgui2::HFont _font;
bool IsBombPlanted();

namespace {

using cse::matchhud::SideView;
namespace hud = cse::hud;

// Layout in HUD units; the classic look draws the stock digit sprites, whose size sets the row height.
constexpr int kTopMargin = 4;
constexpr int kPadding = 6;
constexpr int kGap = 6;
constexpr int kIconSize = 16;
constexpr int kPipSize = 10;
constexpr int kPipGap = 2;
constexpr int kPipRowGap = 3;
// Teams larger than this show one pip and a number instead of a pip per player.
constexpr int kMaxPips = 10;
// The sides leave room for at least this many pips so the bar keeps its width while small teams fill up, and a
// collapsed team's icon and count take this many pip places.
constexpr int kMinPipPlaces = 5;
constexpr int kCollapsedPipPlaces = 3;
constexpr int kLineHeight = 2;
constexpr int kLineGap = 1;
// Smoked text heights in HUD units, at 1080 lines and hud_scale 1.
constexpr int kScoreTextHeight = 22;
constexpr int kTimerTextHeight = 20;
constexpr int kLabelTextHeight = 13;
constexpr int kBoldWeight = 700;
constexpr int kNormalWeight = 500;
constexpr int kFontAntialias = 0x010; // ISurface's antialiased glyph flag.
// The classic HUD draws the timer at alpha 100 out of 255, as the stock timer does.
constexpr int kClassicTimerAlpha = 100;
constexpr int kClassicScoreAlpha = 200;
// Dark enough that the additive digits and icons stay readable over a bright sky.
constexpr int kClassicBackingAlpha = 112;
constexpr int kClassicUnderlineAlpha = 110;
constexpr int kDeadPipAlpha = 60;
constexpr int kOpaque = 255;
// The stock timer flashes red during the last 30 seconds, faster as time runs out; Smoked text turns red for the
// last ten.
constexpr int kPanicSeconds = 30;
constexpr int kSmokedRedSeconds = 10;
constexpr int kSecondsPerMinute = 60;
// The bomb timer pulses during its last ten seconds.
constexpr float kBombPulseSeconds = 10.0f;
constexpr float kPulseRate = 6.0f;
constexpr int kPulseFloorAlpha = 110;
// Rules queries for mp_c4timer are sent at most this often, at the start of a round.
constexpr float kRulesQueryInterval = 10.0f;
// InitHUD's BombDrop for a bomb planted before the player joined follows within this many seconds.
constexpr double kJoinPlantSeconds = 1.0;
// The game sends a defuser the "Defusing" notice and the progress bar together; a bar without one is a plugin's.
constexpr float kDefuseNoticeSeconds = 0.5f;
constexpr const char* kDefuseNotices[] = {"#Defusing_Bomb_With_Defuse_Kit", "#Defusing_Bomb_Without_Defuse_Kit"};
constexpr char kBombTimerRule[] = "mp_c4timer";
constexpr char kBombIcon[] = "cse/c4";
constexpr char kDefuseIcon[] = "cse/defuse";
constexpr char kPlayerIcon[] = "cse/player";
constexpr int kClassicOrangeRed = 255;
constexpr int kClassicOrangeGreen = 160;
constexpr int kClassicOrangeBlue = 0;
// The stock timer's red while it flashes.
constexpr int kClassicPanicGreenBlue = 16;
// Center digits: the bar leaves room for "m:ss" plus one digit of slack, and the classic clock draws four digits.
constexpr int kScoreDigits = 2;
constexpr int kCenterDigits = 5;
// Minutes and seconds each take two digits of the classic clock.
constexpr int kClockFieldDigits = 2;
constexpr int kClockDigits = 2 * kClockFieldDigits;
constexpr std::size_t kWideTextCharacters = 256;
// The bomb countdown's widest forms: "m:ss" in Smoked text and two whole-second digits in the classic look.
constexpr wchar_t kBombClockSample[] = L"0:00";
constexpr int kBombDigits = 2;
constexpr hud::Color kBombRed{255, 72, 48, 255};

cvar_t* g_scoreBar;
cvar_t* g_bombTimer;

struct Fonts {
    vgui2::HFont score{};
    vgui2::HFont timer{};
    vgui2::HFont label{};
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

// Fonts are made in screen pixels for the HUD scale. The engine keeps fonts for the life of the surface, so each
// scale's fonts are made once and kept.
void PrepareFonts(int scale) {
    if (g_fonts.scale == scale) {
        return;
    }
    auto found = g_fontsByScale.find(scale);
    if (found == g_fontsByScale.end()) {
        Fonts fonts;
        fonts.score = MakeFont(kScoreTextHeight * scale, kBoldWeight);
        fonts.timer = MakeFont(kTimerTextHeight * scale, kBoldWeight);
        fonts.label = MakeFont(kLabelTextHeight * scale, kNormalWeight);
        fonts.scale = scale;
        found = g_fontsByScale.emplace(scale, fonts).first;
    }
    g_fonts = found->second;
}

std::wstring Widen(const std::string& text) {
    wchar_t buffer[kWideTextCharacters]{};
    vgui2::localize()->ConvertANSIToUnicode(text.c_str(), buffer, sizeof(buffer));
    return buffer;
}

using cse::hudtext::DrawText;
using cse::hudtext::TextTall;
using cse::hudtext::TextWidth;

hud::Color Scaled(hud::Color color, int alpha) {
    int r = color.r;
    int g = color.g;
    int b = color.b;
    ScaleColors(r, g, b, alpha);
    return {static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g), static_cast<std::uint8_t>(b), color.a};
}

void DrawIcon(const std::string& path, int x, int y, int size, hud::Color color, int alpha, bool additive) {
    const auto texture = cse::hudimages::Find(path, size);
    cse::hudimages::Draw(texture, x, y, size, size, color.r, color.g, color.b, alpha, additive);
}

cse::matchhud::TeamCounts CountTeam(int team) {
    cse::matchhud::TeamCounts counts;
    const int last = static_cast<int>(hud::kMaxPlayers);
    for (int player = 1; player <= last; ++player) {
        gEngfuncs.pfnGetPlayerInfo(player, &g_PlayerInfoList[player]);
        if (!g_PlayerInfoList[player].name || !g_PlayerInfoList[player].name[0]) {
            continue;
        }
        if (g_PlayerExtraInfo[player].teamnumber != team) {
            continue;
        }
        ++counts.total;
        if (!g_PlayerExtraInfo[player].dead) {
            ++counts.alive;
        }
    }
    return counts;
}

int LocalPlayer() {
    const cl_entity_t* local = gEngfuncs.GetLocalPlayer();
    return local ? local->index : 0;
}

// Reads mp_c4timer from the server's rules, for bomb timers on servers that send nothing else.
ServerRulesQuery g_rules;

// Whole HUD units per screen pixel scale: the bar is laid out in HUD units and drawn in screen pixels so its
// icons stay sharp at every hud_scale.
struct Pixels {
    int scale;

    int operator()(int units) const {
        return units * scale;
    }
};

} // namespace

namespace {

bool Spectating() {
    return gViewPortInterface && (g_iUser1 || gEngfuncs.IsSpectateOnly());
}

} // namespace

int SpectatorTopInset() {
    return Spectating() ? gViewPortInterface->GetSpectatorTopBarHeight() : 0;
}

int SpectatorBottomInset() {
    return Spectating() ? gViewPortInterface->GetSpectatorBottomBarHeight() : 0;
}

int CHudMatchBar::Init() {
    gHUD.AddHudElem(this);
    m_iFlags |= HUD_ACTIVE;
    g_scoreBar = CVAR_CREATE("hud_scorebar", "1", FCVAR_ARCHIVE);
    g_bombTimer = CVAR_CREATE("hud_c4timer", "1", FCVAR_ARCHIVE);
    InitHUDData();
    return 1;
}

int CHudMatchBar::VidInit() {
    cse::hudimages::Reset();
    return 1;
}

void CHudMatchBar::Reset() {
    // ResetHUD arrives on every spawn, including respawns while a bomb is planted, so the bomb is kept: the round's
    // end clears it through its score and text messages, and a new map through InitHUDData.
    RequestRules();
}

void CHudMatchBar::InitHUDData() {
    // A new server or map: its bomb timer may differ, so forget the old one and ask again.
    m_bomb = {};
    m_teamScores = {};
    ClearServerOverrides();
    m_flNextRulesQuery = 0.0f;
    m_flHudInitTime = gEngfuncs.GetAbsoluteTime();
    m_flDefuseNotice = -1.0f;
    m_flPendingBarTime = -1.0f;
    RequestRules();
}

void CHudMatchBar::Think() {
    const auto value = g_rules.Poll(gEngfuncs.GetAbsoluteTime());
    if (value) {
        m_bomb.SetRuleLength(static_cast<float>(std::atof(value->c_str())));
    }
}

void CHudMatchBar::RequestRules() {
    if (gHUD.m_flTime < m_flNextRulesQuery || !gEngfuncs.pNetAPI || !gEngfuncs.pDemoAPI ||
        gEngfuncs.pDemoAPI->IsPlayingback()) {
        return;
    }
    net_status_t status{};
    gEngfuncs.pNetAPI->Status(&status);
    if (!status.connected || status.remote_address.type != NA_IP) {
        return;
    }
    m_flNextRulesQuery = gHUD.m_flTime + kRulesQueryInterval;
    const auto& address = status.remote_address;
    const std::uint32_t ip = (static_cast<std::uint32_t>(address.ip[0]) << 24) |
        (static_cast<std::uint32_t>(address.ip[1]) << 16) | (static_cast<std::uint32_t>(address.ip[2]) << 8) |
        static_cast<std::uint32_t>(address.ip[3]);
    // netadr_t keeps the port in network byte order; GoldSrc answers queries on its game port.
    const auto port = static_cast<std::uint16_t>(((address.port & 0xff) << 8) | ((address.port >> 8) & 0xff));
    g_rules.Start(ip, port, kBombTimerRule, gEngfuncs.GetAbsoluteTime());
}

void CHudMatchBar::OnBombPlanted() {
    // A plant reported with the HUD's first messages was there before the player arrived.
    const bool joining = gEngfuncs.GetAbsoluteTime() - m_flHudInitTime < kJoinPlantSeconds;
    m_bomb.Plant(gHUD.m_flTime, !joining);
}

void CHudMatchBar::OnRoundTime(int seconds) {
    if (m_bomb.Planted(gHUD.m_flTime)) {
        m_bomb.RoundTime(gHUD.m_flTime, static_cast<float>(seconds));
    }
}

void CHudMatchBar::OnTeamScore(const char* team, int score) {
    if (!team) {
        return;
    }
    int* stored = nullptr;
    if (!stricmp(team, "TERRORIST")) {
        stored = &m_teamScores[cse::matchhud::kTerrorist];
    } else if (!stricmp(team, "CT")) {
        stored = &m_teamScores[cse::matchhud::kCounterTerrorist];
    }
    if (!stored) {
        return;
    }
    // A team winning the round ends any bomb. Scores resent unchanged, by plugins or to a player who just joined,
    // do not.
    const bool joining = gEngfuncs.GetAbsoluteTime() - m_flHudInitTime < kJoinPlantSeconds;
    if (score > *stored && !joining) {
        m_bomb.End();
    }
    *stored = score;
}

void CHudMatchBar::OnTextMessage(const char* text) {
    if (!text) {
        return;
    }
    constexpr const char* kBombEnds[] = {"#Bomb_Defused", "#Target_Bombed", "#Game_Commencing",
        "#Game_will_restart_in", "#Round_Draw", "#Terrorists_Win", "#CTs_Win"};
    for (const char* ending : kBombEnds) {
        if (!std::strcmp(text, ending)) {
            m_bomb.End();
            return;
        }
    }
    for (const char* notice : kDefuseNotices) {
        if (!std::strcmp(text, notice)) {
            m_flDefuseNotice = gHUD.m_flTime;
            ConfirmLocalDefuse();
            return;
        }
    }
}

void CHudMatchBar::OnLocalBarTime(int seconds) {
    const int local = LocalPlayer();
    if (seconds <= 0) {
        m_flPendingBarTime = -1.0f;
        if (local > 0) {
            m_bomb.LocalDefuse(local, gHUD.m_flTime, 0.0f);
        }
        return;
    }
    m_flPendingBarTime = gHUD.m_flTime;
    m_iPendingBarSeconds = seconds;
    ConfirmLocalDefuse();
}

void CHudMatchBar::ConfirmLocalDefuse() {
    if (m_flPendingBarTime < 0.0f || m_flDefuseNotice < 0.0f ||
        (std::fabs)(m_flPendingBarTime - m_flDefuseNotice) > kDefuseNoticeSeconds) {
        return;
    }
    const int local = LocalPlayer();
    if (local > 0 && g_PlayerExtraInfo[local].teamnumber == cse::matchhud::kCounterTerrorist) {
        m_bomb.LocalDefuse(local, m_flPendingBarTime, static_cast<float>(m_iPendingBarSeconds));
    }
    m_flPendingBarTime = -1.0f;
    m_flDefuseNotice = -1.0f;
}

void CHudMatchBar::SetServerBar(const hud::BarState& bar) {
    m_serverBar = bar;
    m_flServerTimerEnd = gHUD.m_flTime + static_cast<float>(bar.timerValue) / hud::kCentiseconds;
}

void CHudMatchBar::SetServerSide(const hud::SideState& side) {
    m_serverSides[static_cast<std::size_t>(side.side)] = side;
}

void CHudMatchBar::SetServerBomb(const hud::BombState& bomb) {
    m_bomb.Server(bomb, gHUD.m_flTime);
}

void CHudMatchBar::ClearServerOverrides() {
    m_bomb.DropServer();
    m_serverBar.reset();
    for (auto& side : m_serverSides) {
        side.reset();
    }
}

int CHudMatchBar::Draw(float time) {
    m_bDrawsRoundTimer = false;
    if (!g_scoreBar || !g_bombTimer || (gViewPortInterface && gViewPortInterface->IsScoreBoardVisible())) {
        return 1;
    }
    const cse::matchhud::TeamInputs terrorists{m_teamScores[cse::matchhud::kTerrorist],
        CountTeam(cse::matchhud::kTerrorist)};
    const cse::matchhud::TeamInputs counterTerrorists{m_teamScores[cse::matchhud::kCounterTerrorist],
        CountTeam(cse::matchhud::kCounterTerrorist)};
    cse::matchhud::BarInputs inputs;
    inputs.enabled = g_scoreBar->value != 0.0f;
    inputs.hudHidden = (gHUD.m_iHideHUDDisplay & HIDEHUD_ALL) != 0;
    inputs.intermission = gHUD.m_iIntermission != 0;
    inputs.terrorists = terrorists.counts;
    inputs.counterTerrorists = counterTerrorists.counts;
    inputs.terroristScore = terrorists.score;
    inputs.counterTerroristScore = counterTerrorists.score;
    inputs.serverMode = m_serverBar ? m_serverBar->mode : hud::BarMode::Auto;
    if (cse::matchhud::ShowBar(inputs)) {
        const auto left = cse::matchhud::ResolveSide(hud::Side::Left, m_serverSides[0], terrorists, counterTerrorists);
        const auto right = cse::matchhud::ResolveSide(hud::Side::Right, m_serverSides[1], terrorists,
            counterTerrorists);
        m_bDrawsRoundTimer = true;
        DrawBar(time, left, right);
    } else if (g_bombTimer->value != 0.0f && !inputs.intermission && m_bomb.Planted(time)) {
        DrawBombOnly(time);
    }
    return 1;
}

namespace {

enum class CenterKind { None, Round, Bomb, Countdown, Text };

struct Center {
    CenterKind kind{};
    float seconds{};
    std::string text;
    bool known{};
};

struct Palette {
    bool glass{};
    hud::Color text{};
    hud::Color timer{};
    hud::Color backing{};
};

Palette CurrentPalette() {
    Palette palette;
    palette.glass = HudGlassAvailable();
    if (palette.glass) {
        palette.text = {static_cast<std::uint8_t>(cse::ui::Text.r), static_cast<std::uint8_t>(cse::ui::Text.g),
            static_cast<std::uint8_t>(cse::ui::Text.b), kOpaque};
        palette.timer = palette.text;
    } else {
        palette.text = {kClassicOrangeRed, kClassicOrangeGreen, kClassicOrangeBlue, kOpaque};
        palette.timer = palette.text;
    }
    return palette;
}

int TopEdge() {
    return kTopMargin * gHUD.m_iCanvasScale + SpectatorTopInset();
}

// The stock timer's flashing: red and orange alternate faster as the round runs out.
bool PanicRed(int seconds, float time) {
    static float nextToggle = 0.0f;
    static bool red = false;
    if (seconds <= 0) {
        return true;
    }
    if (seconds > kPanicSeconds) {
        red = false;
        nextToggle = 0.0f;
        return false;
    }
    // The stock round timer's flash: it speeds up as the last seconds run out.
    struct FlashStep {
        int seconds;
        double interval;
    };
    constexpr FlashStep kFlashSteps[] = {{2, 0.05}, {5, 0.1}, {10, 0.2}, {20, 0.4}};
    constexpr double kSlowestFlash = 0.8;
    constexpr float kMaxFlashWait = 1.0f;
    if (time > nextToggle || nextToggle - time > kMaxFlashWait) {
        double interval = kSlowestFlash;
        for (const FlashStep& step : kFlashSteps) {
            if (seconds <= step.seconds) {
                interval = step.interval;
                break;
            }
        }
        nextToggle = static_cast<float>(time + interval);
        red = !red;
    }
    return red;
}

int PulseAlpha(float time, float left) {
    if (left > kBombPulseSeconds) {
        return kOpaque;
    }
    const float wave = 0.5f + 0.5f * std::cos(time * kPulseRate);
    return kPulseFloorAlpha + static_cast<int>(wave * (kOpaque - kPulseFloorAlpha));
}

} // namespace

void CHudMatchBar::DrawBar(float time, const SideView& left, const SideView& right) {
    const int scale = gHUD.m_iCanvasScale;
    const Palette palette = CurrentPalette();
    const wrect_t& digit = gHUD.GetSpriteRect(gHUD.m_HUD_number_0);
    const int digitWide = (std::max)(1, digit.right - digit.left);
    const int digitTall = (std::max)(1, digit.bottom - digit.top);

    // Decide what the center shows.
    Center center;
    const bool bombTimer = g_bombTimer->value != 0.0f;
    const auto serverTimer = m_serverBar ? m_serverBar->timer : hud::TimerMode::Auto;
    if (m_bomb.Planted(time) && serverTimer != hud::TimerMode::Text) {
        center.kind = CenterKind::Bomb;
        const auto fuse = m_bomb.Left(time);
        center.known = bombTimer && fuse.has_value();
        center.seconds = fuse.value_or(0.0f);
    } else if (serverTimer == hud::TimerMode::Hidden) {
        center.kind = CenterKind::None;
    } else if (serverTimer == hud::TimerMode::Countdown) {
        center.kind = CenterKind::Countdown;
        center.seconds = (std::max)(0.0f, m_flServerTimerEnd - time);
    } else if (serverTimer == hud::TimerMode::Text) {
        center.kind = CenterKind::Text;
        center.text = m_serverBar->timerText;
    } else if (!(gHUD.m_iHideHUDDisplay & HIDEHUD_TIMER) && !IsBombPlanted()) {
        // Like the stock timer, the round time stays hidden from the plant until the next round starts.
        center.kind = CenterKind::Round;
        center.seconds = (std::max)(0.0f, gHUD.m_roundTimer.m_flTimeEnd - time);
    }

    // Lay the bar out in HUD units, then draw it in screen pixels.
    PrepareFonts(scale);
    const Pixels px{scale};
    const std::wstring leftLabel = Widen(left.label);
    const std::wstring rightLabel = Widen(right.label);
    const int labelTall = TextTall(g_fonts.label);
    const auto labelUnits = [&](const std::wstring& label) {
        return label.empty() ? 0 : (TextWidth(g_fonts.label, label) + scale - 1) / scale + kGap;
    };
    const int scoreUnits = kScoreDigits * digitWide;
    const auto pipPlaces = [](const SideView& side) {
        return side.total > kMaxPips ? kCollapsedPipPlaces : side.total;
    };
    const int places = (std::max)({kMinPipPlaces, pipPlaces(left), pipPlaces(right)});
    const int pipUnits = places * (kPipSize + kPipGap);
    const int sideUnits = (std::max)(kIconSize + kGap + scoreUnits, pipUnits);
    const int leftUnits = sideUnits + labelUnits(leftLabel);
    const int rightUnits = sideUnits + labelUnits(rightLabel);
    const int centerUnits = kCenterDigits * digitWide + 2 * kPadding;
    const int rowUnits = (std::max)(digitTall, kIconSize);
    const int heightUnits = kPadding + rowUnits + kPipRowGap + kPipSize + kPadding + kLineHeight + kLineGap;
    const int widthUnits = 2 * kPadding + leftUnits + centerUnits + rightUnits;
    // The bar is centered on the screen; each side's width differs only by its label.
    const int screenCenter = gHUD.m_iScreenPixelWidth / 2;
    const int top = TopEdge();
    const int barLeft = screenCenter - px(kPadding + leftUnits) - px(centerUnits) / 2;
    const int barWidth = px(widthUnits);
    const int barHeight = px(heightUnits);
    const int rowTop = top + px(kPadding);
    const int centerLeft = screenCenter - px(centerUnits) / 2;
    const int centerRight = centerLeft + px(centerUnits);
    const int pipTop = rowTop + px(rowUnits + kPipRowGap);
    // Where the bomb countdown starts, in screen pixels; the classic digits are drawn after the screen-pixel pass.
    int bombTextLeft = 0;

    {
        CHudScreenPixels screen;
        // Backing: Smoked glass, or a faint dark plate with team-colored underlines.
        const cse::ui::BackdropRect rect{barLeft, top, barWidth, barHeight};
        if (!palette.glass || !DrawHudGlass(rect, vgui2::smoked::Pixels(cse::ui::ControlRadius), cse::ui::Edge)) {
            gEngfuncs.pfnFillRGBABlend(barLeft, top, barWidth, barHeight, 0, 0, 0, kClassicBackingAlpha);
            const int underline = top + barHeight - px(kLineHeight);
            gEngfuncs.pfnFillRGBABlend(barLeft, underline, centerLeft - barLeft, px(kLineHeight), left.color.r,
                left.color.g, left.color.b, kClassicUnderlineAlpha);
            gEngfuncs.pfnFillRGBABlend(centerRight, underline, barLeft + barWidth - centerRight, px(kLineHeight),
                right.color.r, right.color.g, right.color.b, kClassicUnderlineAlpha);
        }

        // Team icons sit next to the center; labels sit at the outer ends.
        const bool additive = !palette.glass;
        const int iconTop = rowTop + px(rowUnits - kIconSize) / 2;
        const int leftIcon = centerLeft - px(kGap + kIconSize);
        const int rightIcon = centerRight + px(kGap);
        DrawIcon(left.icon, leftIcon, iconTop, px(kIconSize), left.color, kOpaque, additive);
        DrawIcon(right.icon, rightIcon, iconTop, px(kIconSize), right.color, kOpaque, additive);
        const int labelTop = rowTop + (px(rowUnits) - labelTall) / 2;
        if (!leftLabel.empty()) {
            DrawText(g_fonts.label, barLeft + px(kPadding), labelTop, leftLabel, left.color, additive);
        }
        if (!rightLabel.empty()) {
            DrawText(g_fonts.label, barLeft + barWidth - px(kPadding) - TextWidth(g_fonts.label, rightLabel), labelTop,
                rightLabel, right.color, additive);
        }

        // Players alive: a pip each, filled from the center outwards.
        const auto drawPips = [&](const SideView& side, bool towardLeft) {
            const int edge = towardLeft ? centerLeft - px(kGap) : centerRight + px(kGap);
            const auto pipLeft = [&](int index) {
                const int offset = px(index * (kPipSize + kPipGap));
                return towardLeft ? edge - offset - px(kPipSize) : edge + offset;
            };
            if (side.total > kMaxPips) {
                DrawIcon(kPlayerIcon, pipLeft(0), pipTop, px(kPipSize), side.color, kOpaque, additive);
                const std::wstring count = Widen(std::to_string(side.alive));
                const int countLeft = towardLeft ? pipLeft(1) + px(kPipSize) - TextWidth(g_fonts.label, count)
                    : pipLeft(1);
                DrawText(g_fonts.label, countLeft, pipTop + (px(kPipSize) - labelTall) / 2, count, side.color,
                    additive);
                return;
            }
            for (int index = 0; index < side.total; ++index) {
                const int alpha = index < side.alive ? kOpaque : kDeadPipAlpha;
                DrawIcon(kPlayerIcon, pipLeft(index), pipTop, px(kPipSize), side.color, alpha, additive);
            }
        };
        drawPips(left, true);
        drawPips(right, false);

        // Smoked text for the scores and the center.
        if (palette.glass) {
            const int scoreTall = TextTall(g_fonts.score);
            const int scoreTop = rowTop + (px(rowUnits) - scoreTall) / 2;
            const std::wstring leftScore = Widen(std::to_string(left.score));
            const std::wstring rightScore = Widen(std::to_string(right.score));
            DrawText(g_fonts.score, leftIcon - px(kGap) - TextWidth(g_fonts.score, leftScore), scoreTop, leftScore,
                left.color, false);
            DrawText(g_fonts.score, rightIcon + px(kIconSize + kGap), scoreTop, rightScore, right.color, false);
        }

        // The center: round time, bomb, or the server's countdown or text.
        const int timerTall = TextTall(g_fonts.timer);
        const int timerTop = rowTop + (px(rowUnits) - timerTall) / 2;
        const auto centerText = [&](const std::wstring& text, hud::Color color) {
            DrawText(g_fonts.timer, screenCenter - TextWidth(g_fonts.timer, text) / 2, timerTop, text, color, false);
        };
        switch (center.kind) {
            case CenterKind::Bomb: {
                const int alpha = center.known ? PulseAlpha(time, center.seconds) : kOpaque;
                // The icon and the countdown are centered together; the countdown's widest form sets the width, so
                // the icon stays put when the time switches to tenths.
                const int textWide = !center.known ? 0
                    : palette.glass ? TextWidth(g_fonts.timer, kBombClockSample) : px(kBombDigits * digitWide);
                const int iconLeft = screenCenter - (px(kIconSize) + (center.known ? px(kGap) + textWide : 0)) / 2;
                bombTextLeft = iconLeft + px(kIconSize + kGap);
                DrawIcon(kBombIcon, iconLeft, iconTop, px(kIconSize), kBombRed, alpha, additive);
                if (center.known && palette.glass) {
                    const std::wstring text = Widen(cse::matchhud::FormatClock(center.seconds, true));
                    DrawText(g_fonts.timer, bombTextLeft, timerTop, text, kBombRed, false);
                }
                // Draining lines along the bottom: the fuse, and a defuse above it.
                const int lineTop = top + barHeight - px(kLineHeight);
                const float length = m_bomb.Length();
                if (center.known && length > 0.0f) {
                    const int lineWide = static_cast<int>(barWidth * (std::min)(1.0f, center.seconds / length));
                    gEngfuncs.pfnFillRGBA(barLeft + (barWidth - lineWide) / 2, lineTop, lineWide, px(kLineHeight),
                        kBombRed.r, kBombRed.g, kBombRed.b, kOpaque);
                }
                const auto defuseLeft = m_bomb.DefuseLeft(time);
                if (bombTimer && defuseLeft && m_bomb.DefuseLength() > 0.0f) {
                    const auto ct = cse::matchhud::TeamColor(cse::matchhud::kCounterTerrorist);
                    const int defuseWide = static_cast<int>(barWidth * (std::min)(1.0f,
                        *defuseLeft / m_bomb.DefuseLength()));
                    gEngfuncs.pfnFillRGBA(barLeft + (barWidth - defuseWide) / 2,
                        lineTop - px(kLineHeight + kLineGap), defuseWide, px(kLineHeight), ct.r, ct.g, ct.b, kOpaque);
                    DrawIcon(kDefuseIcon, screenCenter - px(kPipSize) / 2, pipTop, px(kPipSize), ct, kOpaque,
                        additive);
                }
                break;
            }
            case CenterKind::Round:
            case CenterKind::Countdown:
                if (palette.glass) {
                    const bool red = center.seconds < kSmokedRedSeconds;
                    const auto clock = Widen(cse::matchhud::FormatClock(center.seconds, false));
                    centerText(clock, red ? kBombRed : palette.timer);
                }
                break;
            case CenterKind::Text:
                centerText(Widen(center.text), palette.timer);
                break;
            case CenterKind::None:
                break;
        }
    }

    if (palette.glass) {
        return;
    }
    // The classic look draws numbers with the HUD's digit sprites on the HUD canvas, like the stock timer.
    const auto toCanvas = [scale](int pixels) {
        return pixels / scale;
    };
    const int digitTop = toCanvas(rowTop) + (rowUnits - digitTall) / 2;
    // DrawHudNumber draws at most three digits, so numbers go through it one digit at a time. A number shorter than
    // its slots leaves the leading ones blank, or zero with fillZero.
    const auto drawDigits = [digitWide, digitTop](int x, int number, int slots, bool fillZero, hud::Color color) {
        const std::string digits = std::to_string((std::max)(0, number));
        for (int slot = static_cast<int>(digits.size()); slot < slots; ++slot) {
            if (fillZero) {
                x = gHUD.DrawHudNumber(x, digitTop, DHN_DRAWZERO, 0, color.r, color.g, color.b);
            } else {
                x += digitWide;
            }
        }
        for (const char digit : digits) {
            x = gHUD.DrawHudNumber(x, digitTop, DHN_DRAWZERO, digit - '0', color.r, color.g, color.b);
        }
        return x;
    };
    const auto drawScore = [&](const SideView& side, int rightEdge, bool alignRight) {
        const hud::Color color = Scaled(side.color, kClassicScoreAlpha);
        // GetNumWidth counts digits, not pixels.
        const int width = static_cast<int>(std::to_string(side.score).size()) * digitWide;
        const int x = alignRight ? rightEdge - width : rightEdge;
        constexpr int kScoreSlots = 1;
        drawDigits(x, side.score, kScoreSlots, false, color);
    };
    drawScore(left, toCanvas(centerLeft) - kGap - kIconSize - kGap, true);
    drawScore(right, toCanvas(centerRight) + kGap + kIconSize + kGap, false);
    const int canvasCenter = toCanvas(screenCenter);
    if (center.kind == CenterKind::Round || center.kind == CenterKind::Countdown) {
        const int seconds = static_cast<int>(center.seconds);
        hud::Color color{kClassicOrangeRed, kClassicOrangeGreen, kClassicOrangeBlue, kOpaque};
        if (PanicRed(seconds, time)) {
            color = {kClassicOrangeRed, kClassicPanicGreenBlue, kClassicPanicGreenBlue, kOpaque};
        } else {
            color = Scaled(color, kClassicTimerAlpha);
        }
        const int colonWidth = digitWide / 2;
        int x = canvasCenter - (kClockDigits * digitWide + colonWidth) / 2;
        const int textY = digitTop - (gHUD.m_iFontEngineHeight - gHUD.m_iFontHeight) / 2 - 1;
        x = drawDigits(x, seconds / kSecondsPerMinute, kClockFieldDigits, false, color);
        x += gEngfuncs.pfnVGUI2DrawCharacterAdd(x, textY, ':', color.r, color.g, color.b, _font);
        drawDigits(x, seconds % kSecondsPerMinute, kClockFieldDigits, true, color);
    } else if (center.kind == CenterKind::Bomb && center.known) {
        const hud::Color color = Scaled(kBombRed, PulseAlpha(time, center.seconds));
        const int seconds = static_cast<int>(std::ceil(center.seconds));
        drawDigits(toCanvas(bombTextLeft), seconds, kBombDigits, false, color);
    }
}

void CHudMatchBar::DrawBombOnly(float time) {
    const int scale = gHUD.m_iCanvasScale;
    const Palette palette = CurrentPalette();
    const Pixels px{scale};
    PrepareFonts(scale);
    const auto left = m_bomb.Left(time);
    const bool known = left.has_value();
    const float seconds = left.value_or(0.0f);
    const std::wstring text = known ? Widen(cse::matchhud::FormatClock(seconds, true)) : std::wstring();
    // Sized for the countdown's widest form, so the badge keeps its size when the time switches to tenths.
    const int textWide = TextWidth(g_fonts.timer, kBombClockSample);
    const int width = px(2 * kPadding + kIconSize) + (known ? px(kGap) + textWide : 0);
    const int height = px(2 * kPadding + kIconSize) + px(kLineHeight + kLineGap);
    const int x = gHUD.m_iScreenPixelWidth / 2 - width / 2;
    const int y = TopEdge();

    CHudScreenPixels screen;
    const cse::ui::BackdropRect rect{x, y, width, height};
    if (!palette.glass || !DrawHudGlass(rect, vgui2::smoked::Pixels(cse::ui::ControlRadius), cse::ui::Edge)) {
        gEngfuncs.pfnFillRGBABlend(x, y, width, height, 0, 0, 0, kClassicBackingAlpha);
    }
    const int alpha = known ? PulseAlpha(time, seconds) : kOpaque;
    DrawIcon(kBombIcon, x + px(kPadding), y + px(kPadding), px(kIconSize), kBombRed, alpha, !palette.glass);
    if (known) {
        DrawText(g_fonts.timer, x + px(kPadding + kIconSize + kGap), y + (px(2 * kPadding + kIconSize) -
            TextTall(g_fonts.timer)) / 2, text, kBombRed, !palette.glass);
        const float length = m_bomb.Length();
        if (length > 0.0f) {
            const int lineWide = static_cast<int>(width * (std::min)(1.0f, seconds / length));
            gEngfuncs.pfnFillRGBA(x + (width - lineWide) / 2, y + height - px(kLineHeight), lineWide, px(kLineHeight),
                kBombRed.r, kBombRed.g, kBombRed.b, kOpaque);
        }
    }
}
