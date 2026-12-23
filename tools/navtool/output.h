#pragma once

#include <cstddef>
#include <string>

namespace cse::botbrain::navtool {

// Prints an error; false, so that a command can return it.
bool Fail(const std::string &error);

// Writes a file whole, or leaves none; prints what went wrong.
bool WriteWholeFile(const std::string &path, const void *data, std::size_t size);

} // namespace cse::botbrain::navtool
