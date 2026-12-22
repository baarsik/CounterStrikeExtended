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

void LongValueIsReleased(std::size_t length) {
    // The stored block size is a short; every length must still be freed by the allocator that made it.
    const std::string text(length, 'v');
    KeyValues* root = new KeyValues("root");
    root->SetString("value", text.c_str());
    Check(text == root->GetString("value", ""), "A long value was not kept");
    root->SetString("value", "short");
    Check(std::strcmp(root->GetString("value", ""), "short") == 0, "A long value was not replaced");
    root->SetString("value", text.c_str());
    root->deleteThis();
}

constexpr int MaximumKeyDepth = 256;

// A file with levels nested blocks named "n" under the root, the deepest one holding a value, and a key after them.
std::string NestedFile(int levels) {
    std::string text = "root { ";
    for (int level = 0; level < levels; ++level) {
        text += "n { ";
    }
    text += "leaf \"1\" ";
    for (int level = 0; level < levels; ++level) {
        text += "} ";
    }
    return text + "after \"2\" }";
}

int NestedLevels(KeyValues* root) {
    int levels = 0;
    for (KeyValues* key = root->FindKey("n", false); key != nullptr; key = key->FindKey("n", false)) {
        ++levels;
    }
    return levels;
}

void NestingIsLimited() {
    // The leaf is one level below the blocks, so this is the deepest file that still loads whole.
    KeyValues* root = LoadExact(NestedFile(MaximumKeyDepth - 1).c_str());
    Check(NestedLevels(root) == MaximumKeyDepth - 1, "A file within the nesting limit was cut");
    KeyValues* deepest = root;
    while (KeyValues* next = deepest->FindKey("n", false)) {
        deepest = next;
    }
    Check(deepest->GetInt("leaf", 0) == 1, "The deepest value within the limit was lost");
    Check(root->GetInt("after", 0) == 2, "The key after nested blocks was lost");
    root->deleteThis();

    constexpr int StackExhaustingLevels = 200000;
    root = LoadExact(NestedFile(StackExhaustingLevels).c_str());
    Check(NestedLevels(root) == MaximumKeyDepth, "The nesting limit was not applied");
    Check(root->GetInt("after", 0) == 2, "The key after a skipped block was lost");
    root->deleteThis();

    // Quoted braces inside a skipped block are values and must not end it early.
    std::string text = "root { ";
    for (int level = 0; level < MaximumKeyDepth; ++level) {
        text += "n { ";
    }
    text += "skipped { close \"}\" open \"{\" empty \"\" inner { a b } } ";
    for (int level = 0; level < MaximumKeyDepth; ++level) {
        text += "} ";
    }
    text += "after \"2\" }";
    root = LoadExact(text.c_str());
    Check(NestedLevels(root) == MaximumKeyDepth, "The blocks around a skipped one were lost");
    Check(root->GetInt("after", 0) == 2, "A quoted brace ended a skipped block");
    root->deleteThis();

    // A file that ends inside a skipped block stops the reader.
    text.clear();
    for (int level = 0; level < StackExhaustingLevels; ++level) {
        text += "n { ";
    }
    root = LoadExact(text.c_str());
    root->deleteThis();
}

void SlashesCountAsNesting() {
    // Each '/' in a key name creates a level, so blocks with such names reach the limit sooner.
    constexpr int SlashesPerKey = 200;
    constexpr int Blocks = 3000;
    std::string name;
    for (int slash = 0; slash < SlashesPerKey; ++slash) {
        name += "n/";
    }
    name += "n";
    std::string text = "root { ";
    for (int block = 0; block < Blocks; ++block) {
        text += "\"" + name + "\" { ";
    }
    for (int block = 0; block < Blocks; ++block) {
        text += "} ";
    }
    text += "\"a/b\" \"3\" after \"2\" }";
    KeyValues* root = LoadExact(text.c_str());
    Check(NestedLevels(root) == SlashesPerKey + 1, "Slashes in key names were not counted");
    Check(root->GetInt("a/b", 0) == 3, "A short path was not created");
    Check(root->GetInt("after", 0) == 2, "The key after a skipped path was lost");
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
    if (test == "sizes" || test == "all") {
        // Around the largest short and around one unsigned short, where a truncated size would name a pool block.
        for (const std::size_t length : {32766, 32767, 32768, 65534, 65535, 65536, 65545, 131072}) {
            LongValueIsReleased(length);
            CheckReleased("A long value leaked");
        }
    }
    if (test == "depth" || test == "all") {
        NestingIsLimited();
        CheckReleased("Nested blocks leaked");
        SlashesCountAsNesting();
        CheckReleased("Nested paths leaked");
    }
    std::printf("PASS %s KeyValues %s values\n", KV_COPY, test.c_str());
    return 0;
}
