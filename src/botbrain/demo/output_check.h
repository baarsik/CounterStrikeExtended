#pragma once

#include <string>
#include <vector>

namespace cse::botbrain::demo {

// Whether two paths lead to one file, however they are spelled: over links, and
// in other letter case where the file system ignores it. For files that are not
// there yet, whether creating both would give one.
bool SameFile(const std::string &left, const std::string &right);

// Whether a command may write its outputs: none of them is a file it reads, and
// no two are one file. Call it before opening or removing any output, for either
// destroys the input. Empty paths stand for files not asked for.
bool CheckOutputs(const std::vector<std::string> &outputs, const std::vector<std::string> &inputs, std::string &error);

} // namespace cse::botbrain::demo
