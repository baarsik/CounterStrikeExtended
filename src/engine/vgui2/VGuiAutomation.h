#pragma once

// Developer toolkit that lets test automation inspect and drive VGUI2 menus through console commands.
// The vgui_* commands require developer 1. See docs/vgui-automation.md.
namespace cse::vgui_automation {

// Game UI operations the toolkit cannot reach without BaseUI's private state.
struct GameUIControl {
    void (*activate)();
    void (*hide)();
    bool (*isActive)();
};

// Registers the console commands and opens the -automation inbox. Later calls only refresh gameUI.
void Init(const GameUIControl& gameUI);

// Runs queued automation steps and polls the inbox. BaseUI calls it once per frame before VGUI runs its frame.
void Frame();

// Reports the cursor position that automation injected, until the real mouse moves.
bool GetCursorOverride(int& x, int& y);

// Hands the cursor back to the real mouse.
void OnRealMouseMotion();

} // namespace cse::vgui_automation
