#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// What the client library and the first VGUI library do with a picture file. They have their own versions of the types
// of the engine, so they stay in their own source files.
void ShowClientPicture(const std::vector<std::uint8_t>& file, bool invertAlpha);
void LoadClientFont(const std::vector<std::uint8_t>& file);

// Reads all bytes, so that the address checks see a picture that is smaller than its size says.
void ReadAll(const void* data, std::size_t size);
