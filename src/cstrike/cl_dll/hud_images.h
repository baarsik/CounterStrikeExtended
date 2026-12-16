#pragma once

#include <string_view>

// Textures for HUD images named by the server or built into the client. Built-in icons ("cse/<name>") live in
// gfx/cse_hud/ with double-size copies in gfx/cse_hud/2x/; other names are game paths the server has already
// had the client download. Textures are created on first use and kept for the session.
namespace cse::hudimages {

struct Texture {
    int id{};
    int wide{};
    int tall{};
};

// The texture for a validated image path, choosing the double-size copy of a built-in icon when the drawn size
// is above its natural size. Returns an empty texture when the file is missing or failed to load.
Texture Find(std::string_view path, int drawnTall);

// Draws a texture tinted by the color into a rectangle of the current HUD canvas, additively like HUD sprites
// or blended by alpha.
void Draw(const Texture& texture, int x, int y, int wide, int tall, int r, int g, int b, int a, bool additive);

// Forgets every texture, for a new video mode.
void Reset();

} // namespace cse::hudimages
