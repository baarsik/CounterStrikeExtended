#include "output.h"

#include <cstdio>

namespace cse::botbrain::navtool {

bool Fail(const std::string &error) {
    std::fprintf(stderr, "navtool: %s\n", error.c_str());
    return false;
}

bool WriteWholeFile(const std::string &path, const void *data, std::size_t size) {
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return Fail("cannot create " + path);
    }

    const bool written = std::fwrite(data, 1, size, file) == size;
    if (std::fclose(file) != 0 || !written) {
        std::remove(path.c_str());
        return Fail("cannot write " + path);
    }

    return true;
}

} // namespace cse::botbrain::navtool
