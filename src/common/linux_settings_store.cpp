// The Linux target builds only the dedicated server and has no native per-user
// settings domain. Reads find no value and writes are refused, so callers keep
// their defaults exactly as they do for a missing macOS preference.
#include "mac_settings_store.h"

namespace cse {
namespace mac_settings {

bool ReadBytes(const char*, void*, std::size_t, std::size_t* requiredBytes) noexcept {
    if (requiredBytes) {
        *requiredBytes = 0;
    }
    return false;
}

bool WriteBytes(const char*, const void*, std::size_t) noexcept {
    return false;
}

bool WriteString(const char*, const char*) noexcept {
    return false;
}

bool ReadInt32(const char*, std::int32_t&) noexcept {
    return false;
}

bool WriteInt32(const char*, std::int32_t) noexcept {
    return false;
}

} // namespace mac_settings
} // namespace cse
