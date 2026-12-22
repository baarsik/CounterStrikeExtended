#pragma once

#include <memory>

namespace cse {
namespace render {

// Reports system memory pressure so the renderer can drop cached textures on its own thread.
class MemoryPressureMonitor {
public:
    MemoryPressureMonitor();
    ~MemoryPressureMonitor();
    MemoryPressureMonitor(const MemoryPressureMonitor&) = delete;
    MemoryPressureMonitor& operator=(const MemoryPressureMonitor&) = delete;

    // True once for each period of pressure.
    bool Consume();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
}
