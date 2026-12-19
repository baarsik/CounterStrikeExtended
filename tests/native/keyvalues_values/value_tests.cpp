// Runs the actual KeyValues loader of one production copy against a counting memory system.
// run_tests.py compiles this file with the owning target's flags and links the production KeyValues.cpp.
#include KV_HEADER
#include KV_INTERFACE_HEADER

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

namespace {
int livePoolBlocks;
int liveHeapBlocks;
std::vector<std::string> symbols;

void Check(bool value, const char* message) {
    if (!value) {
        std::fprintf(stderr, "FAIL %s: %s (pool %d, heap %d)\n", KV_COPY, message, livePoolBlocks, liveHeapBlocks);
        std::exit(EXIT_FAILURE);
    }
}

void* AllocatePool(int size) {
    ++livePoolBlocks;
    return std::calloc(1, static_cast<std::size_t>(size));
}

void FreePool(void* memory) {
    if (memory != nullptr) {
        --livePoolBlocks;
        std::free(memory);
    }
}

HKeySymbol Symbol(const char* name) {
    for (std::size_t index = 0; index < symbols.size(); ++index) {
        if (symbols[index] == name) {
            return static_cast<HKeySymbol>(index);
        }
    }
    symbols.push_back(name);
    return static_cast<HKeySymbol>(symbols.size() - 1);
}

const char* SymbolName(HKeySymbol symbol) {
    if (symbol < 0 || static_cast<std::size_t>(symbol) >= symbols.size()) {
        return "";
    }
    return symbols[static_cast<std::size_t>(symbol)].c_str();
}
}

// Values longer than the pool threshold use the global array allocator.
void* operator new[](std::size_t size) {
    void* memory = std::malloc(size);
    if (memory == nullptr) {
        throw std::bad_alloc();
    }
    ++liveHeapBlocks;
    return memory;
}

void operator delete[](void* memory) noexcept {
    if (memory != nullptr) {
        --liveHeapBlocks;
        std::free(memory);
    }
}

void operator delete[](void* memory, std::size_t) noexcept {
    operator delete[](memory);
}

#if defined(KV_PURE_INTERFACE)
namespace {
class CountingKeyValues final : public IKeyValues {
public:
    void RegisterSizeofKeyValues(int) override {}
    void* AllocKeyValuesMemory(int size) override {
        return AllocatePool(size);
    }
    void FreeKeyValuesMemory(void* memory) override {
        FreePool(memory);
    }
    HKeySymbol GetSymbolForString(const char* name) override {
        return Symbol(name);
    }
    const char* GetStringForSymbol(HKeySymbol symbol) override {
        return SymbolName(symbol);
    }
    void GetLocalizedFromANSI(const char*, wchar_t* output, int) override {
        output[0] = 0;
    }
    void GetANSIFromLocalized(const wchar_t*, char* output, int) override {
        output[0] = 0;
    }
    void AddKeyValuesToMemoryLeakList(void*, HKeySymbol) override {}
    void RemoveKeyValuesFromMemoryLeakList(void*) override {}
};

CountingKeyValues countingSystem;
}

IKeyValues* keyvalues() {
    return &countingSystem;
}
#else
// The engine copy's interface declares non-pure members, so the fixture defines them.
void IKeyValues::RegisterSizeofKeyValues(int) {}

void* IKeyValues::AllocKeyValuesMemory(int size) {
    return AllocatePool(size);
}

void IKeyValues::FreeKeyValuesMemory(void* memory) {
    FreePool(memory);
}

HKeySymbol IKeyValues::GetSymbolForString(const char* name) {
    return Symbol(name);
}

const char* IKeyValues::GetStringForSymbol(HKeySymbol symbol) {
    return SymbolName(symbol);
}

void IKeyValues::GetLocalizedFromANSI(const char*, wchar_t* output, int) {
    output[0] = 0;
}

void IKeyValues::GetANSIFromLocalized(const wchar_t*, char* output, int) {
    output[0] = 0;
}

void IKeyValues::AddKeyValuesToMemoryLeakList(void*, HKeySymbol) {}

void IKeyValues::RemoveKeyValuesFromMemoryLeakList(void*) {}

namespace {
IKeyValues countingSystem;
}

IKeyValues* keyvalues() {
    return &countingSystem;
}
#endif

namespace {
constexpr int HeapValueLength = 300;

void CheckReleased(const char* message) {
    Check(livePoolBlocks == 0 && liveHeapBlocks == 0, message);
}

void DuplicateKey(const std::string& first, const std::string& second) {
    KeyValues* root = new KeyValues("root");
    const std::string text = "root { key \"" + first + "\" key \"" + second + "\" }";
    root->LoadFromBuffer(text.c_str());
    Check(second == root->GetString("key", ""), "The last duplicate value was not kept");
    root->deleteThis();
}

void ReloadOverString() {
    KeyValues* root = new KeyValues("root");
    root->SetString("key", "before");
    root->LoadFromBuffer("root { key after }");
    Check(std::strcmp(root->GetString("key", ""), "after") == 0, "Reloaded value was not kept");
    root->deleteThis();
}

void ParentValueSurvives() {
    // A key holds its own string beside an existing child (adding a new child would make it a plain section).
    KeyValues* outer = new KeyValues("outer");
    KeyValues* section = outer->FindKey("section", true);
    section->SetString("child", "old");
    outer->SetString("section", "parent value");
    section->LoadFromBuffer("section { child new }");
    Check(std::strcmp(section->GetString("child", ""), "new") == 0, "Child value was not replaced");
    Check(std::strcmp(outer->GetString("section", ""), "parent value") == 0, "Loading a child freed the parent value");
    outer->deleteThis();
}

// The copy ends at its terminator, so AddressSanitizer reports any read past it.
KeyValues* LoadExact(const char* text) {
    const std::size_t size = std::strlen(text) + 1;
    char* copy = static_cast<char*>(std::malloc(size));
    std::memcpy(copy, text, size);
    KeyValues* root = new KeyValues("root");
    root->LoadFromBuffer(copy);
    std::free(copy);
    return root;
}

void TruncatedBufferStops(const char* text, const char* message) {
    KeyValues* root = LoadExact(text);
    Check(std::strcmp(root->GetString("a", ""), "1") == 0, message);
    root->deleteThis();
}

void QuotedBracesAreValues() {
    // Saved "{" and "}" strings are quoted, so they must read back as values rather than block delimiters.
    KeyValues* root = LoadExact("root { open \"{\" close \"}\" after \"1\" }");
    Check(std::strcmp(root->GetString("open", ""), "{") == 0, "A quoted opening brace was not read as a value");
    Check(std::strcmp(root->GetString("close", ""), "}") == 0, "A quoted closing brace was not read as a value");
    Check(std::strcmp(root->GetString("after", ""), "1") == 0, "A quoted brace ended the block");
    root->deleteThis();
}

void LongPathSegmentFits() {
    // A segment longer than the reader's 256-byte name buffer is cut to fit it.
    constexpr std::size_t LongSegmentLength = 300;
    const std::string path = std::string(LongSegmentLength, 'k') + "/child";
    KeyValues* root = new KeyValues("root");
    KeyValues* child = root->FindKey(path.c_str(), true);
    Check(child != nullptr, "A long path segment was not created");
    Check(root->FindKey(path.c_str(), false) == child, "A long path segment was not found again");
    root->deleteThis();
}
}

int main(int argc, char** argv) {
    const std::string test = argc > 1 ? argv[1] : "all";
    const std::string heapFirst(HeapValueLength, 'a');
    const std::string heapSecond(HeapValueLength, 'b');

    if (test == "duplicate" || test == "all") {
        DuplicateKey("one", "two");
        CheckReleased("Duplicate short value leaked");
        DuplicateKey(heapFirst, heapSecond);
        CheckReleased("Duplicate long value leaked");
        DuplicateKey("short", heapSecond);
        CheckReleased("Short value replaced by a long one leaked");
    }
    if (test == "reload" || test == "all") {
        ReloadOverString();
        CheckReleased("Value replaced by a reload leaked");
    }
    if (test == "parent" || test == "all") {
        ParentValueSurvives();
        CheckReleased("Parent or child values leaked");
    }
    if (test == "tokens" || test == "all") {
        TruncatedBufferStops("root { a \"1\" }", "A complete buffer was not read");
        TruncatedBufferStops("root { a \"1\" b \"open", "An unterminated quote was not stopped");
        TruncatedBufferStops("root { a \"1\" // comment", "A comment at the end was not stopped");
        TruncatedBufferStops("root { a \"1\" ", "A missing closing brace was not stopped");
        TruncatedBufferStops("root { a \"1\" b \"x\\", "A backslash at the end was not stopped");
        TruncatedBufferStops("root { a \"1\" /", "A slash at the end was not stopped");
        TruncatedBufferStops("root { a \"1\" b", "A key without a value was not stopped");
        CheckReleased("Truncated buffers leaked");
        QuotedBracesAreValues();
        CheckReleased("Quoted brace values leaked");
    }
    if (test == "findkey" || test == "all") {
        LongPathSegmentFits();
        CheckReleased("Long path segments leaked");
    }
    std::printf("PASS %s KeyValues %s values\n", KV_COPY, test.c_str());
    return 0;
}
