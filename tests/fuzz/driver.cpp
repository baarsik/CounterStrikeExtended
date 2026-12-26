// Runs a fuzz target without libFuzzer: every saved input first, then a fixed number of changed copies of them. The
// same build and seed always produce the same inputs, so a failure here can be repeated.
#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define CSE_FUZZ_ADDRESS_SANITIZER 1
#endif
#endif
#if defined(CSE_FUZZ_ADDRESS_SANITIZER)
#include <sanitizer/common_interface_defs.h>
#endif

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

namespace {
using Bytes = std::vector<std::uint8_t>;

constexpr const char* FailedInput = "failed-input.bin";
constexpr std::size_t MaximumBytes = 1 << 16;
constexpr unsigned MaximumChanges = 4;
// Counts, sizes and offsets at the limits of their types find most missing range checks.
constexpr std::int32_t EdgeValues[] = {0, 1, -1, 2, 4, 16, 64, 127, 128, 255, 256, 1024, 4096, 32767, 32768, 65535, 65536,
    0x01000000, 0x10000000, 0x40000000, INT32_MAX, INT32_MIN, INT32_MIN + 1, INT32_MAX - 1};

const Bytes* currentInput = nullptr;

void SaveCurrentInput() {
    if (currentInput == nullptr) {
        return;
    }
    if (std::FILE* file = std::fopen(FailedInput, "wb")) {
        std::fwrite(currentInput->data(), 1, currentInput->size(), file);
        std::fclose(file);
        std::fprintf(stderr, "The input that failed is saved as %s\n", FailedInput);
    }
    currentInput = nullptr;
}

void OnSignal(int number) {
    SaveCurrentInput();
    std::signal(number, SIG_DFL);
    std::raise(number);
}

void Run(const Bytes& input) {
    currentInput = &input;
    // An exact copy makes a read past the end visible to the address checks.
    std::uint8_t* copy = static_cast<std::uint8_t*>(std::malloc(input.size() + (input.empty() ? 1 : 0)));
    if (copy == nullptr) {
        std::fputs("Out of memory\n", stderr);
        std::exit(EXIT_FAILURE);
    }
    std::copy(input.begin(), input.end(), copy);
    LLVMFuzzerTestOneInput(copy, input.size());
    std::free(copy);
    currentInput = nullptr;
}

class Mutator {
public:
    explicit Mutator(std::uint32_t seed) : m_Random(seed) {}

    std::size_t Below(std::size_t limit) { return limit == 0 ? 0 : m_Random() % limit; }

    Bytes Change(const std::vector<Bytes>& inputs) {
        Bytes result = inputs[Below(inputs.size())];
        for (std::size_t changes = 1 + Below(MaximumChanges); changes > 0; --changes) {
            ChangeOnce(result, inputs);
        }
        result.resize(std::min(result.size(), MaximumBytes));
        return result;
    }

private:
    void ChangeOnce(Bytes& bytes, const std::vector<Bytes>& inputs) {
        enum Kind { FlipBit, SetByte, SetShort, SetLong, Truncate, Repeat, Remove, Splice, KindCount };
        const Kind kind = static_cast<Kind>(Below(KindCount));
        const std::size_t position = Below(bytes.size());
        const std::size_t count = 1 + Below(std::min<std::size_t>(bytes.size() - position, 64));
        const std::int32_t edge = EdgeValues[Below(std::size(EdgeValues))];
        if (bytes.empty()) {
            bytes.push_back(static_cast<std::uint8_t>(m_Random()));
            return;
        }
        switch (kind) {
        case FlipBit:
            bytes[position] ^= static_cast<std::uint8_t>(1u << Below(8));
            break;
        case SetByte:
            bytes[position] = static_cast<std::uint8_t>(m_Random());
            break;
        case SetShort:
            Store(bytes, position, edge, sizeof(std::int16_t));
            break;
        case SetLong:
            Store(bytes, position, edge, sizeof(std::int32_t));
            break;
        case Truncate:
            bytes.resize(position);
            break;
        case Repeat: {
            const Bytes part = Slice(bytes, position, count);
            bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(position), part.begin(), part.end());
            break;
        }
        case Remove: {
            const std::size_t end = std::min(bytes.size(), position + count);
            bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(position),
                bytes.begin() + static_cast<std::ptrdiff_t>(end));
            break;
        }
        default: {
            const Bytes& other = inputs[Below(inputs.size())];
            const std::size_t start = Below(other.size());
            bytes.resize(position);
            bytes.insert(bytes.end(), other.begin() + static_cast<std::ptrdiff_t>(start), other.end());
            break;
        }
        }
    }

    static Bytes Slice(const Bytes& bytes, std::size_t position, std::size_t count) {
        const std::size_t end = std::min(bytes.size(), position + count);
        return Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(position),
            bytes.begin() + static_cast<std::ptrdiff_t>(end));
    }

    static void Store(Bytes& bytes, std::size_t position, std::int32_t value, std::size_t size) {
        std::memcpy(bytes.data() + position, &value, std::min(size, bytes.size() - position));
    }

    // The standard fixes the numbers of this generator, but not those of its distributions.
    std::mt19937 m_Random;
};

std::vector<Bytes> ReadInputs(const std::filesystem::path& source) {
    std::vector<std::filesystem::path> paths;
    if (std::filesystem::is_regular_file(source)) {
        paths.push_back(source);
    } else {
        for (const auto& entry : std::filesystem::directory_iterator(source)) {
            if (entry.is_regular_file()) {
                paths.push_back(entry.path());
            }
        }
    }
    std::sort(paths.begin(), paths.end());
    std::vector<Bytes> inputs;
    for (const std::filesystem::path& path : paths) {
        std::ifstream stream(path, std::ios::binary);
        inputs.emplace_back(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }
    return inputs;
}
}

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "Usage: %s <folder or one input> <changed inputs> <seed>\n", argv[0]);
        return EXIT_FAILURE;
    }
#if defined(CSE_FUZZ_ADDRESS_SANITIZER)
    __sanitizer_set_death_callback(SaveCurrentInput);
#else
    std::signal(SIGSEGV, OnSignal);
#endif
    // The address checks leave this signal to the program.
    std::signal(SIGABRT, OnSignal);
    const std::vector<Bytes> inputs = ReadInputs(argv[1]);
    if (inputs.empty()) {
        std::fprintf(stderr, "%s has no inputs\n", argv[1]);
        return EXIT_FAILURE;
    }
    for (const Bytes& input : inputs) {
        Run(input);
    }
    const unsigned long count = std::strtoul(argv[2], nullptr, 10);
    Mutator mutator(static_cast<std::uint32_t>(std::strtoul(argv[3], nullptr, 10)));
    for (unsigned long i = 0; i < count; ++i) {
        Run(mutator.Change(inputs));
    }
    std::printf("PASS %zu saved and %lu changed inputs\n", inputs.size(), count);
    return EXIT_SUCCESS;
}
