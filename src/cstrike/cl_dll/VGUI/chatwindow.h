#pragma once

// The chat as a VGUI2 window: scrollable history, text selection, clipboard and sent-line recall in place of the
// engine's one-line messagemode prompt. hud_chat_window 0 restores the engine prompt.

// Chat lines the window keeps; saytext.cpp keeps the same number of sources to re-render them in a new language.
inline constexpr int ChatWindowHistoryLines = 100;

void ChatWindow_Init();

// HUD_Key_Event: true when the key opened the window, so the engine must not run its messagemode binding.
bool ChatWindow_KeyEvent(int down, int keynum, const char* binding);

// The engine's first look at a game key press: true when the window used it (Escape closing the window), so the
// engine neither runs its binding nor opens the main menu.
bool ChatWindow_ConsumeKeyPress(int key);

// Every client frame, also while the main menu is up.
void ChatWindow_Frame();

bool ChatWindow_IsOpen();
void ChatWindow_Close();

// One history line in colored pieces: color is r g b in 0..1, or null for the normal chat color (con_color).
void ChatWindow_BeginLine();
void ChatWindow_AddText(const wchar_t* text, int length, const float* color);
void ChatWindow_EndLine();

// Forgets every history line, before saytext.cpp adds them again in a new language.
void ChatWindow_ClearHistory();
