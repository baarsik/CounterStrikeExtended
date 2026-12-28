#include "NativeEngineMemory.h"

#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace memory = cse_native_engine_memory;

namespace {
void Check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

#if !defined(CSE_WITHOUT_HEAP_REFERENCE)
#include "cases.inc"
#include "golden.inc"
#endif
#include "heap_budgets.h"

#if !defined(CSE_WITHOUT_HEAP_REFERENCE)
void ReferenceCases() {
    for (const Case& item : Cases) {
        int bytes = item.initial;
        for (std::size_t index = 1; index < item.arguments.size(); ++index) {
            if (item.arguments[index] == "-heapsize") {
                if (index + 1 < item.arguments.size()) {
                    Check(memory::ParseHeapArgument(item.arguments[index + 1].c_str(), bytes), "valid heap argument");
                }
                break;
            }
        }
        const memory::PhysicalMemory physical = item.physical == 0
            ? memory::ClassifyPhysicalMemory(0, 1)
            : memory::ClassifyPhysicalMemory(static_cast<std::int64_t>(item.physical), 1);
        memory::HeapPlan plan{-91, false};
        Check(memory::PlanHeap(bytes, physical, item.dedicated, plan) == memory::PlanStatus::Ready,
            "all valid Windows oracle cases admitted");
        for (const std::string& argument : item.arguments) {
            if (argument == "-minmemory") {
                plan.bytes = memory::kMinimumHeapBytes;
                break;
            }
        }
        Check(ExpectedRequestedBytes(item, LegacyBudgets) == ExpectedBytes[item.id],
            "budget model reproduces the measured Win32 requested heap bytes");
        Check(plan.bytes == ExpectedRequestedBytes(item, NativeBudgets),
            "requested heap bytes follow the Win32 rules with this pointer width's budgets");
        Check(plan.usedUnknownFallback == (bytes < memory::kMinimumHeapBytes && item.physical == 0),
            "unknown fallback is distinguished from successful large-RAM query");
    }
}
#endif

void InvalidArguments() {
    const char* rejected[]{nullptr, "-1", "-2097152", "2097152", "2147483647", "999999999999999999999999"};
    for (const char* argument : rejected) {
        int unchanged = 731;
        errno = EDOM;
        Check(!memory::ParseHeapArgument(argument, unchanged), "negative or overflowing request rejected");
        Check(unchanged == 731 && errno == EDOM, "invalid request has no output or errno mutation");
    }
    int value = 0;
    Check(memory::ParseHeapArgument("2097151suffix", value) && value == 2147482624, "last safe KiB multiply");
    Check(memory::ParseHeapArgument("-0", value) && value == 0, "negative zero retains atoi behavior");
    Check(memory::ParseHeapArgument("nonnumeric", value) && value == 0, "nonnumeric retains automatic atoi zero");
    Check(memory::ParseHeapArgument("\t+14336tail", value) && value == 14680064, "ASCII prefix behavior");
}

void PhysicalFailures() {
    struct Case {
        std::int64_t pages;
        std::int64_t pageBytes;
        memory::QueryStatus status;
    };
    const Case cases[]{
        {-1, 4096, memory::QueryStatus::InvalidPageCount},
        {0, 4096, memory::QueryStatus::InvalidPageCount},
        {4096, -1, memory::QueryStatus::InvalidPageSize},
        {4096, 0, memory::QueryStatus::InvalidPageSize},
        {INT64_MAX, 3, memory::QueryStatus::ProductOverflow}
    };
    for (const Case& item : cases) {
        const memory::PhysicalMemory physical = memory::ClassifyPhysicalMemory(item.pages, item.pageBytes);
        Check(physical.status == item.status && physical.totalBytes == 0, "unknown query reason, no invented RAM");
        for (const bool dedicated : {false, true}) {
            memory::HeapPlan plan{-91, false};
            Check(memory::PlanHeap(0, physical, dedicated, plan) == memory::PlanStatus::Ready,
                "unknown query uses approved fallback");
            Check(plan.bytes == (dedicated ? NativeBudgets.dedicated : NativeBudgets.automatic)
                && plan.usedUnknownFallback, "unknown query uses the automatic client/dedicated budgets");
        }
    }
    const auto high = memory::ClassifyPhysicalMemory(4294971392ll, 4096);
    Check(high.status == memory::QueryStatus::Known && high.totalBytes == 17592202821632ull,
        "page count above uint32 remains full width");
    const auto largest = memory::ClassifyPhysicalMemory(INT64_MAX, 2);
    Check(largest.status == memory::QueryStatus::Known && largest.totalBytes == UINT64_MAX - 1,
        "checked product supports full unsigned result");
    memory::HeapPlan plan{-91, true};
    Check(memory::PlanHeap(0, high, false, plan) == memory::PlanStatus::Ready
        && plan.bytes == NativeBudgets.automatic && !plan.usedUnknownFallback,
        "known high memory uses the automatic client budget");
    const auto low = memory::ClassifyPhysicalMemory(15728639, 1);
    plan = {-91, true};
    Check(memory::PlanHeap(0, low, true, plan) == memory::PlanStatus::PhysicalMemoryTooSmall,
        "known under15MiB remains fatal before dedicated/min overrides");
    Check(plan.bytes == -91 && plan.usedUnknownFallback, "rejected plan output unchanged");
    Check(memory::PlanHeap(67108864, low, true, plan) == memory::PlanStatus::Ready && plan.bytes == 67108864,
        "explicit configured heap bypasses physical policy");
}
}

int main() {
    static_assert(sizeof(int) == 4 && INT_MAX == 2147483647, "actual host heap field domain");
#if !defined(CSE_WITHOUT_HEAP_REFERENCE)
    ReferenceCases();
    std::puts("PASS pure: 116 measured Windows cases");
#endif
    InvalidArguments();
    PhysicalFailures();
    Check(memory::AllocateHeap(0) == nullptr && memory::AllocateHeap(NativeBudgets.maximum + 1) == nullptr,
        "allocator refuses requests outside approved arena ceiling");
    memory::HeapPlan explicitPlan{-91, false};
    Check(memory::PlanHeap(NativeBudgets.maximum + 1, memory::PhysicalMemory{memory::QueryStatus::Known, 0}, false,
              explicitPlan) == memory::PlanStatus::Ready && explicitPlan.bytes == NativeBudgets.maximum,
        "explicit requests are capped at the ceiling for this pointer width");
    void* empty = nullptr;
    int bytes = 14680064;
    memory::ReleaseHeap(empty, bytes);
    Check(empty == nullptr && bytes == 0, "partial-init release clears record");
    std::printf("PASS pure: budgets (automatic %d, dedicated %d, ceiling %d); bounded CLI; "
        "full-width query and explicit unknown statuses\n", NativeBudgets.automatic, NativeBudgets.dedicated,
        NativeBudgets.maximum);
}
