#pragma once

// Expected requested heap bytes for a measured Win32 reference row under a set of heap budgets.
// The Win32 budgets reproduce the frozen golden values; the native budgets are the deliberate
// 64-bit scaling. Both are written out here rather than read from NativeEngineMemory.h.
struct HeapBudgets {
    int automatic;
    int dedicated;
    int maximum;
};

constexpr int kExpectedMinimumHeapBytes = 14680064;
constexpr unsigned long long kExpectedLegacyPhysicalCeiling = 0x7fffffffull;
constexpr HeapBudgets LegacyBudgets{134217728, 41943040, 134217728};
#if INTPTR_MAX > INT32_MAX
constexpr HeapBudgets NativeBudgets{268435456, 83886080, 1073741824};
#else
constexpr HeapBudgets NativeBudgets = LegacyBudgets;
#endif

#if !defined(CSE_WITHOUT_HEAP_REFERENCE)
inline int ExpectedRequestedBytes(const Case& item, const HeapBudgets& budgets) {
    int configured = item.initial;
    for (std::size_t index = 1; index < item.arguments.size(); ++index) {
        if (item.arguments[index] == "-heapsize") {
            if (index + 1 < item.arguments.size()) {
                cse_native_engine_memory::ParseHeapArgument(item.arguments[index + 1].c_str(), configured);
            }
            break;
        }
    }
    for (const std::string& argument : item.arguments) {
        if (argument == "-minmemory") {
            return kExpectedMinimumHeapBytes;
        }
    }
    if (configured >= kExpectedMinimumHeapBytes) {
        return configured < budgets.maximum ? configured : budgets.maximum;
    }
    if (item.dedicated) {
        return budgets.dedicated;
    }
    if (item.physical == 0 || item.physical > kExpectedLegacyPhysicalCeiling) {
        return budgets.automatic;
    }
    int half = static_cast<int>(item.physical / 2);
    if (half < kExpectedMinimumHeapBytes) {
        half = kExpectedMinimumHeapBytes;
    }
    return half < budgets.automatic ? half : budgets.automatic;
}
#endif
