#pragma once

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <exception>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace smoke_test {

// Prints every measured value and remembers whether one was outside its limits.
class Checks {
public:
    void InRange(const std::string& what, double value, double low, double high) {
        // Written so that a value that is not a number fails.
        const bool passes = value >= low && value <= high;
        std::printf("%s %s: %.6g, allowed %.6g to %.6g\n", passes ? "  ok" : "FAIL", what.c_str(), value, low, high);
        failed |= !passes;
    }

    void AtMost(const std::string& what, double value, double limit) {
        const bool passes = value <= limit;
        std::printf("%s %s: %.6g, allowed at most %.6g\n", passes ? "  ok" : "FAIL", what.c_str(), value, limit);
        failed |= !passes;
    }

    void AtLeast(const std::string& what, double value, double limit) {
        const bool passes = value >= limit;
        std::printf("%s %s: %.6g, required at least %.6g\n", passes ? "  ok" : "FAIL", what.c_str(), value, limit);
        failed |= !passes;
    }

    void True(const std::string& what, bool condition) {
        std::printf("%s %s\n", condition ? "  ok" : "FAIL", what.c_str());
        failed |= !condition;
    }

    bool Failed() const {
        return failed;
    }

private:
    bool failed = false;
};

// Calls job(0) to job(count - 1) on several threads.
inline void InParallel(int count, const std::function<void(int)>& job) {
    constexpr unsigned MostThreads = 8;
    std::atomic<int> next{0};
    std::vector<std::thread> threads;
    const unsigned wanted = std::min(std::max(std::thread::hardware_concurrency(), 1u), MostThreads);
    for (unsigned i = 0; i < wanted; ++i) {
        threads.emplace_back([&] {
            for (int index = next++; index < count; index = next++) {
                job(index);
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
}

// Runs the case named by the first argument.
inline int RunCase(int argumentCount, char** arguments,
    const std::map<std::string, std::function<void(Checks&)>>& cases) {
    const auto found = argumentCount > 1 ? cases.find(arguments[1]) : cases.end();
    if (found == cases.end()) {
        std::fprintf(stderr, "Name one of these cases:\n");
        for (const auto& [name, run] : cases) {
            std::fprintf(stderr, "  %s\n", name.c_str());
        }
        return 2;
    }
    Checks checks;
    try {
        found->second(checks);
    } catch (const std::exception& error) {
        std::printf("FAIL %s\n", error.what());
        return 1;
    }
    return checks.Failed() ? 1 : 0;
}

} // namespace smoke_test
