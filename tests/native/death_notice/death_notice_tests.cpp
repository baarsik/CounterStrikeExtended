#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "death_message_extra.h"

namespace cse::ui {
enum class KillfeedInvolvement { None, Credit, Death };
} // namespace cse::ui

namespace cse::hudscale {
// Production allows larger scales. Most scenarios check the layout of an unscaled canvas.
static int MaximumScale = 1;
} // namespace cse::hudscale

struct cvar_t {
    float value;
};

#include "notices.inc"

struct Rect {
    int left;
    int right;
    int top;
    int bottom;
};

struct DrawEvent {
    std::string text;
    int sprite;
    int x;
    int y;
    std::array<float, 3> color;
};

static std::vector<DrawEvent> events;
static int fontHeight = 33;
static int selectedSprite = 0;
static std::array<float, 3> spriteColor;
static std::array<float, 3> textColor;
static bool spectateOnly = false;
static int g_iUser1 = 0;
static int ScreenWidth = 1000;
static constexpr int glyphAdvance = 8;
static float g_ColorYellow[3] = {1.0f, 0.7f, 0.0f};

// Status icon texture IDs: first badge's normal size, then its double size, and so on.
static constexpr int firstIconTexture = 100;
static constexpr int iconSizes = 2;
struct IconSize {
    int wide;
    int tall;
};
// Shipped normal-size icon widths in kDeathRarityBadges order; double-size icons double both dimensions.
static constexpr int iconWidths[] = {24, 17, 32, 34, 27, 26, 18, 27, 18};
static constexpr int iconHeight = 16;
static std::map<int, IconSize> loadedIcons;

static int IconTexture(std::uint32_t bit, int size) {
    for (std::size_t index = 0; index < kDeathRarityBadgeCount; ++index) {
        if (kDeathRarityBadges[index].bit == bit) {
            return firstIconTexture + static_cast<int>(index) * iconSizes + size;
        }
    }
    throw std::runtime_error("unknown rarity bit");
}

static void LoadShippedIcons() {
    for (std::size_t index = 0; index < kDeathRarityBadgeCount; ++index) {
        const int texture = firstIconTexture + static_cast<int>(index) * iconSizes;
        loadedIcons[texture] = {iconWidths[index], iconHeight};
        loadedIcons[texture + 1] = {iconWidths[index] * 2, iconHeight * 2};
    }
}

struct Hud {
    float m_flTime = 10.0f;
    int m_iCanvasScale = 1;
    std::array<Rect, 4> rects = {{{0, 0, 0, 0}, {0, 32, 0, 16}, {0, 12, 0, 16}, {0, 20, 0, 16}}};
    int GetSprite(int id) {
        return id;
    }

    Rect& GetSpriteRect(int id) {
        return rects.at(id);
    }

    int GetSpriteWidth(int id) {
        return rects.at(id).right - rects.at(id).left;
    }

    int GetSpriteHeight(int id) {
        return rects.at(id).bottom - rects.at(id).top;
    }

    void DrawAtScale(int scale) {
        ScreenWidth = ScreenWidth * m_iCanvasScale / scale;
        m_iCanvasScale = scale;
    }
} gHUD;

class CHudDrawScale {
public:
    explicit CHudDrawScale(int scale) : previous_(gHUD.m_iCanvasScale) {
        gHUD.DrawAtScale(scale);
    }

    ~CHudDrawScale() {
        gHUD.DrawAtScale(previous_);
    }

private:
    int previous_;
};

class CHudScreenPixels : public CHudDrawScale {
public:
    CHudScreenPixels() : CHudDrawScale(1) {
    }
};

struct KillfeedTextPassthrough {
    KillfeedTextPassthrough() {
    }
};

struct Viewport {
    bool tutor = false;
    bool allowed = true;
    bool IsTutorTextWindowOpen() {
        return tutor;
    }

    bool AllowedToPrintText() {
        return allowed;
    }

    int GetSpectatorTopBarHeight() {
        return 80;
    }
} viewport;
static Viewport* gViewPortInterface = &viewport;

struct Engine {
    bool IsSpectateOnly() {
        return spectateOnly;
    }

    void pfnDrawConsoleStringLen(const char* text, int* width, int* height) {
        *width = static_cast<int>(std::strlen(text)) * glyphAdvance / gHUD.m_iCanvasScale;
        *height = fontHeight / gHUD.m_iCanvasScale;
    }

    void pfnDrawSetTextColor(float r, float g, float b) {
        textColor = {r, g, b};
    }

    int pfnDrawConsoleString(int x, int y, char* text) {
        events.push_back({text, 0, x, y, textColor});
        return x + static_cast<int>(std::strlen(text)) * glyphAdvance / gHUD.m_iCanvasScale;
    }
} gEngfuncs;

static void SPR_Set(int sprite, int r, int g, int b) {
    selectedSprite = sprite;
    spriteColor = {static_cast<float>(r), static_cast<float>(g), static_cast<float>(b)};
}

static void SPR_DrawAdditive(int, int x, int y, const Rect*) {
    events.push_back({"", selectedSprite, x, y, spriteColor});
}

static void DrawKillfeedGlass(cse::ui::KillfeedInvolvement, int, int, int, int, int) {
}

static bool GetKillfeedIconSize(int texture, int& wide, int& tall) {
    const auto found = loadedIcons.find(texture);
    wide = found == loadedIcons.end() ? 0 : found->second.wide;
    tall = found == loadedIcons.end() ? 0 : found->second.tall;
    return wide > 0 && tall > 0;
}

// Icons record their texture ID in the sprite field.
static void DrawKillfeedIcon(int texture, int x, int y, int wide, int tall, int r, int g, int b) {
    const auto found = loadedIcons.find(texture);
    if (found == loadedIcons.end() || found->second.wide != wide || found->second.tall != tall) {
        throw std::runtime_error("icon drawn at a size other than its own");
    }
    events.push_back({"", texture, x, y, {static_cast<float>(r), static_cast<float>(g), static_cast<float>(b)}});
}

class CHudDeathNotice {
public:
    int Draw(float time);
    int GetDeathNoticeY();
    int IconScale();
    int m_HUD_d_skull = 3;
    int m_iDeathNoticeGap = 40;
    int m_iDeathNoticeTop = 32;
    int m_iDeathTextGap = 5;
    int m_iDeathNoticeGapRight = 12;
    int m_iRarityIcons[kDeathRarityBadgeCount][iconSizes]{};
    CHudDeathNotice() {
        for (std::size_t index = 0; index < kDeathRarityBadgeCount; ++index) {
            for (int size = 0; size < iconSizes; ++size) {
                m_iRarityIcons[index][size] = firstIconTexture + static_cast<int>(index) * iconSizes + size;
            }
        }
    }
};

#include "bodies.inc"

static void Require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

static DeathNoticeItem Notice() {
    DeathNoticeItem notice{};
    std::strcpy(notice.szKiller, "killer");
    std::strcpy(notice.szVictim, "victim");
    notice.iId = 1;
    notice.iHeadShotId = 2;
    notice.flDisplayTime = 15.0f;
    return notice;
}

static void CheckEvent(std::size_t index, const char* text, int sprite, int x, int y) {
    const DrawEvent& event = events.at(index);
    Require(event.text == text && event.sprite == sprite && event.x == x && event.y == y,
        "event " + std::to_string(index) + ": expected text=" + text + " sprite=" + std::to_string(sprite)
        + " x=" + std::to_string(x) + " y=" + std::to_string(y) + "; got text=" + event.text
        + " sprite=" + std::to_string(event.sprite) + " x=" + std::to_string(event.x)
        + " y=" + std::to_string(event.y));
}

static void CheckHeadshotRow(std::size_t first, int textY, int weaponY, int headshotY) {
    CheckEvent(first, "killer", 0, 833, textY);
    CheckEvent(first + 1, "", 1, 886, weaponY);
    CheckEvent(first + 2, "", 2, 923, headshotY);
    CheckEvent(first + 3, "victim", 0, 940, textY);
}

static void Run(const std::string& scenario) {
    CHudDeathNotice hud;
    LoadShippedIcons();
    rgDeathNoticeList[0] = Notice();
    if (scenario.rfind("font-", 0) == 0) {
        struct FontCase {
            int height;
            int textY;
            int spriteY;
        };
        constexpr FontCase cases[] = {{13, 33, 32}, {16, 32, 32}, {21, 32, 34}, {28, 32, 38}, {33, 32, 40},
            {70, 32, 59}};
        for (const FontCase& font : cases) {
            if (scenario == "font-" + std::to_string(font.height)) {
                fontHeight = font.height;
                Require(hud.Draw(10.0f) == 1, "draw return");
                Require(events.size() == 4, "headshot row draw count");
                CheckHeadshotRow(0, font.textY, font.spriteY, font.spriteY);
                return;
            }
        }
    } else if (scenario == "independent-heights" || scenario == "taller-sprite") {
        gHUD.rects[1].bottom = scenario == "taller-sprite" ? 40 : 10;
        gHUD.rects[2].bottom = 24;
        hud.Draw(10.0f);
        Require(events.size() == 4, "independent sprite draw count");
        const bool tallerSprite = scenario == "taller-sprite";
        CheckHeadshotRow(0, tallerSprite ? 35 : 32, tallerSprite ? 32 : 43, tallerSprite ? 40 : 36);
        return;
    } else if (scenario == "no-headshot") {
        rgDeathNoticeList[0].iHeadShotId = -1;
        hud.Draw(10.0f);
        Require(events.size() == 3, "no headshot draw count");
        CheckEvent(0, "killer", 0, 850, 32);
        CheckEvent(1, "", 1, 903, 40);
        CheckEvent(2, "victim", 0, 940, 32);
        return;
    } else if (scenario == "assistant-rarity") {
        std::strcpy(rgDeathNoticeList[0].szAssistant, " + ally");
        rgDeathNoticeList[0].rarity = regamedll_death::kHeadshot | regamedll_death::kInAir | regamedll_death::kNoScope;
        hud.Draw(10.0f);
        Require(events.size() == 7, "assistant and rarity draw count");
        CheckEvent(0, "killer", 0, 732, 32);
        CheckEvent(1, " + ally", 0, 780, 32);
        CheckEvent(2, "", 1, 841, 40);
        CheckEvent(3, "", 2, 878, 40);
        CheckEvent(4, "", IconTexture(regamedll_death::kNoScope, 0), 895, 40);
        CheckEvent(5, "", IconTexture(regamedll_death::kInAir, 0), 917, 40);
        CheckEvent(6, "victim", 0, 940, 32);
        Require(events[4].color == events[2].color && events[5].color == events[2].color, "icons use weapon tint");
        return;
    } else if (scenario == "icon-sizes") {
        gHUD.rects[1].bottom = 32;
        rgDeathNoticeList[0].rarity = regamedll_death::kNoScope;
        hud.Draw(10.0f);
        Require(events.size() == 5, "double-size icon draw count");
        CheckEvent(0, "killer", 0, 794, 32);
        CheckEvent(1, "", 1, 847, 32);
        CheckEvent(2, "", 2, 884, 40);
        CheckEvent(3, "", IconTexture(regamedll_death::kNoScope, 1), 901, 32);
        CheckEvent(4, "victim", 0, 940, 32);
        return;
    } else if (scenario == "domination-began") {
        rgDeathNoticeList[0].rarity = regamedll_death::kDominationBegan | regamedll_death::kDomination;
        hud.Draw(10.0f);
        Require(events.size() == 5, "domination start draws one badge");
        CheckEvent(0, "killer", 0, 802, 32);
        CheckEvent(1, "", 1, 855, 40);
        CheckEvent(2, "", 2, 892, 40);
        CheckEvent(3, "", IconTexture(regamedll_death::kDominationBegan, 0), 909, 40);
        CheckEvent(4, "victim", 0, 940, 32);
        return;
    } else if (scenario == "icon-fallback") {
        loadedIcons.erase(IconTexture(regamedll_death::kRevenge, 0));
        loadedIcons.erase(IconTexture(regamedll_death::kRevenge, 1));
        rgDeathNoticeList[0].rarity = regamedll_death::kRevenge;
        hud.Draw(10.0f);
        Require(events.size() == 5, "label fallback draw count");
        CheckEvent(0, "killer", 0, 788, 32);
        CheckEvent(1, "", 1, 841, 40);
        CheckEvent(2, "", 2, 878, 40);
        CheckEvent(3, "[REV]", 0, 895, 32);
        CheckEvent(4, "victim", 0, 940, 32);
        Require(events[3].color == std::array<float, 3>{1.0f, 0.7f, 0.0f}, "label color");
        return;
    } else if (scenario == "narrow-optional-text") {
        ScreenWidth = 320;
        std::strcpy(rgDeathNoticeList[0].szAssistant, " + exceptionally_long_assistant_name");
        rgDeathNoticeList[0].rarity = regamedll_death::kKillerBlind | regamedll_death::kNoScope |
            regamedll_death::kPenetrated | regamedll_death::kThroughSmoke | regamedll_death::kAssistedFlash |
            regamedll_death::kRevenge;
        hud.Draw(10.0f);
        Require(events.size() == 7, "narrow row retains assistant and two rarity badges");
        CheckEvent(0, "killer", 0, 6, 32);
        CheckEvent(1, " + exception", 0, 54, 32);
        CheckEvent(2, "", 1, 155, 40);
        CheckEvent(3, "", 2, 192, 40);
        CheckEvent(4, "", IconTexture(regamedll_death::kKillerBlind, 0), 209, 40);
        CheckEvent(5, "", IconTexture(regamedll_death::kNoScope, 0), 238, 40);
        CheckEvent(6, "victim", 0, 260, 32);
        return;
    } else if (scenario == "suicide") {
        rgDeathNoticeList[0].iSuicide = 1;
        hud.Draw(10.0f);
        Require(events.size() == 3, "suicide draw count");
        CheckEvent(0, "", 1, 886, 40);
        CheckEvent(1, "", 2, 923, 40);
        CheckEvent(2, "victim", 0, 940, 32);
        return;
    } else if (scenario == "non-player") {
        rgDeathNoticeList[0].iNonPlayerKill = 1;
        hud.Draw(10.0f);
        Require(events.size() == 3, "non-player draw count");
        CheckEvent(0, "killer", 0, 833, 32);
        CheckEvent(1, "", 1, 886, 40);
        CheckEvent(2, "", 2, 923, 40);
        return;
    } else if (scenario == "skull-fallback") {
        rgDeathNoticeList[0].iId = -1;
        rgDeathNoticeList[0].iHeadShotId = -1;
        rgDeathNoticeList[0].iSuicide = 1;
        hud.Draw(10.0f);
        Require(events.size() == 2, "skull fallback draw count");
        CheckEvent(0, "", 3, 915, 40);
        CheckEvent(1, "victim", 0, 940, 32);
        return;
    } else if (scenario == "rows") {
        float killerColor[] = {0.6f, 0.8f, 1.0f};
        float victimColor[] = {1.0f, 0.25f, 0.25f};
        rgDeathNoticeList[0].KillerColor = killerColor;
        rgDeathNoticeList[0].VictimColor = victimColor;
        rgDeathNoticeList[0].iTeamKill = 1;
        rgDeathNoticeList[1] = Notice();
        hud.Draw(10.0f);
        Require(events.size() == 8, "two row draw count");
        CheckHeadshotRow(0, 32, 40, 40);
        CheckHeadshotRow(4, 72, 80, 80);
        Require(events[0].color == std::array<float, 3>{0.6f, 0.8f, 1.0f}, "killer color");
        Require(events[3].color == std::array<float, 3>{1.0f, 0.25f, 0.25f}, "victim color");
        Require(events[1].color == std::array<float, 3>{10.0f, 240.0f, 10.0f}, "teamkill weapon color");
        Require(events[2].color == events[1].color, "teamkill headshot color");
        Require(events[5].color == std::array<float, 3>{255.0f, 80.0f, 0.0f}, "normal weapon color");
        return;
    } else if (scenario == "scaled-canvas") {
        cse::hudscale::MaximumScale = 4;
        rgDeathNoticeList[1] = Notice();
        hud.Draw(10.0f);
        Require(events.size() == 8, "scaled row draw count");
        // The 33-pixel font is nearest two 16-pixel sprites, so the canvas is half as wide: 500 units.
        for (int row = 0; row < 2; ++row) {
            const std::size_t first = static_cast<std::size_t>(row) * 4;
            const int y = 16 + row * 20;
            CheckEvent(first, "killer", 0, 396, y);
            CheckEvent(first + 1, "", 1, 422, y);
            CheckEvent(first + 2, "", 2, 456, y);
            CheckEvent(first + 3, "victim", 0, 470, y);
        }
        Require(gHUD.m_iCanvasScale == 1 && ScreenWidth == 1000, "canvas scale restored");
        return;
    } else if (scenario == "row-limit") {
        cvar_t limit{2.0f};
        hudDeathNoticeMax = &limit;
        for (int row = 0; row < 3; ++row) {
            rgDeathNoticeList[row] = Notice();
            rgDeathNoticeList[row].szVictim[0] = static_cast<char>('A' + row);
        }
        hud.Draw(10.0f);
        Require(events.size() == 8, "only two rows drawn");
        CheckEvent(3, "Bictim", 0, 940, 32);
        CheckEvent(7, "Cictim", 0, 940, 72);
        Require(rgDeathNoticeList[2].iId == 0, "dropped row leaves the end empty");
        return;
    } else if (scenario == "lifecycle") {
        rgDeathNoticeList[0].flDisplayTime = 9.0f;
        rgDeathNoticeList[1] = Notice();
        rgDeathNoticeList[1].flDisplayTime = 100.0f;
        hud.Draw(10.0f);
        Require(events.size() == 4, "expired item removed without skipping next row");
        CheckHeadshotRow(0, 32, 40, 40);
        Require(rgDeathNoticeList[0].flDisplayTime == 16.0f, "display deadline capped");
        Require(rgDeathNoticeList[1].iId == 0, "list tail cleared by compaction");
        events.clear();
        hud.Draw(16.0f);
        Require(events.size() == 4, "deadline inclusive");
        events.clear();
        hud.Draw(17.0f);
        Require(events.empty() && rgDeathNoticeList[0].iId == 0, "expired list empty");
        return;
    } else if (scenario == "gates") {
        viewport.tutor = true;
        hud.Draw(10.0f);
        Require(events.empty(), "tutor suppresses draws");
        viewport.tutor = false;
        viewport.allowed = false;
        hud.Draw(10.0f);
        Require(events.empty(), "print gate suppresses draws");
        viewport.allowed = true;
        hud.Draw(10.0f);
        Require(events.size() == 4, "printing resumes");
        CheckHeadshotRow(0, 32, 40, 40);
        return;
    } else if (scenario == "spectator") {
        g_iUser1 = 1;
        hud.Draw(10.0f);
        Require(events.size() == 4, "spectator draw count");
        CheckHeadshotRow(0, 80, 88, 88);
        events.clear();
        g_iUser1 = 0;
        spectateOnly = true;
        hud.Draw(10.0f);
        Require(events.size() == 4, "spectate-only draw count");
        CheckHeadshotRow(0, 80, 88, 88);
        return;
    }
    throw std::runtime_error("unknown scenario " + scenario);
}

int main(int argc, char** argv) {
    try {
        Require(argc == 2, "expected scenario argument");
        Run(argv[1]);
        std::cout << "PASS " << argv[1] << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
