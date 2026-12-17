#include "native_mouse_window.h"

namespace cse {
// The Linux dedicated server opens no window. Without a window property the
// native mouse window never binds, so input stays with SDL's own handling.
NativeMousePlatform NativeMouseDefaultPlatform() {
    return {nullptr, nullptr, nullptr, nullptr};
}
} // namespace cse
