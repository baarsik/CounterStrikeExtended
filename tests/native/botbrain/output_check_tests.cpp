// Which outputs a tool that reads recordings may write: never a file it reads.

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "demo/map_files.h"
#include "demo/output_check.h"

namespace {

using namespace cse::botbrain::demo;
namespace fs = std::filesystem;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "output_check_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

bool WriteFile(const std::string &path) {
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }

    const bool written = std::fputs("content", file) >= 0;
    return std::fclose(file) == 0 && written;
}

bool Exists(const std::string &path) {
    std::error_code error;
    return fs::exists(path, error);
}

void TestSpellings(const std::string &directory) {
    const std::string file = directory + "/match.bbsnap";
    const std::string other = directory + "/other.bbsnap";
    CHECK(WriteFile(file));
    CHECK(WriteFile(other));
    CHECK(SameFile(file, file));
    CHECK(SameFile(file, directory + "/./match.bbsnap"));
    CHECK(SameFile(file, directory + "/inner/../match.bbsnap"));
    std::error_code error;
    const std::string absolute = fs::absolute(file, error).string();
    const std::string relative = fs::proximate(file, error).string();
    CHECK(SameFile(absolute, relative));
    // The same content makes no two files one.
    CHECK(!SameFile(file, other));
    CHECK(!SameFile(file, directory + "/match.bbsnap.txt"));
    // There or not, as the file system has it.
    CHECK(SameFile(file, directory + "/MATCH.bbsnap") == Exists(directory + "/MATCH.bbsnap"));
}

void TestNotThereYet(const std::string &directory) {
    const std::string file = directory + "/new.txt";
    std::error_code error;
    CHECK(SameFile(file, directory + "/./new.txt"));
    CHECK(SameFile(file, directory + "/inner/../new.txt"));
    CHECK(SameFile(fs::absolute(file, error).string(), fs::proximate(file, error).string()));
    CHECK(!SameFile(file, directory + "/newer.txt"));
    CHECK(!SameFile(file, directory + "/inner/new.txt"));
    // In a folder that is not there either.
    CHECK(SameFile(directory + "/missing/new.txt", directory + "/missing/./new.txt"));
    CHECK(!SameFile(directory + "/missing/new.txt", file));
    CHECK(!SameFile("", ""));
    // Without a folder in the path.
    CHECK(SameFile("output_check_new.txt", "./output_check_new.txt"));

    // Two that would become one when both are made, in a folder with files and in an empty one.
    const bool ignoresCase = Exists(directory + "/INNER");
    CHECK(SameFile(file, directory + "/NEW.txt") == ignoresCase);
    CHECK(SameFile(directory + "/inner/new.txt", directory + "/INNER/New.txt") == ignoresCase);
    CHECK(!Exists(file));
}

void TestLinks(const std::string &directory) {
    const std::string file = directory + "/linked.bbsnap";
    const std::string hard = directory + "/hard.bbsnap";
    const std::string soft = directory + "/soft.bbsnap";
    const std::string folder = directory + "/folder";
    const std::string dangling = directory + "/dangling.txt";
    const std::string chained = directory + "/chained.txt";
    const std::string looping = directory + "/looping.txt";
    CHECK(WriteFile(file));
    std::error_code error;
    fs::create_hard_link(file, hard, error);
    CHECK(!error);
    CHECK(SameFile(file, hard));

    fs::create_symlink("linked.bbsnap", soft, error);
    if (error) {
        std::puts("output check: symbolic links need rights this account lacks; not checked");
        return;
    }

    CHECK(SameFile(file, soft));
    CHECK(SameFile(soft, hard));
    fs::create_directory_symlink("inner", folder, error);
    CHECK(!error);
    CHECK(SameFile(folder + "/new.txt", directory + "/inner/new.txt"));
    CHECK(!SameFile(folder + "/new.txt", directory + "/new.txt"));

    // Links to a file that is not there: writing to them makes it.
    fs::create_symlink("target.txt", dangling, error);
    CHECK(!error);
    fs::create_symlink(fs::absolute(dangling, error), chained, error);
    CHECK(!error);
    CHECK(SameFile(dangling, directory + "/target.txt"));
    CHECK(SameFile(chained, directory + "/target.txt"));
    CHECK(!SameFile(dangling, directory + "/new.txt"));
    // One that leads nowhere must not hold the check up.
    fs::create_symlink("looping.txt", looping, error);
    CHECK(!error);
    CHECK(!SameFile(looping, directory + "/target.txt"));
}

void TestCheckOutputs(const std::string &directory) {
    const std::string input = directory + "/match.bbsnap";
    const std::string model = directory + "/policy.bbmodel";
    const std::string output = directory + "/result.txt";
    CHECK(WriteFile(input));
    CHECK(WriteFile(model));
    std::string error;
    CHECK(CheckOutputs({ output }, { input, model }, error) && error.empty());
    CHECK(CheckOutputs({ output, directory + "/result.bbroll" }, { input, model }, error) && error.empty());
    // A file not asked for is no collision, not even with another one.
    CHECK(CheckOutputs({ output, "", "" }, { input, "" }, error) && error.empty());

    // The message names the output as it was given.
    const std::string spelled = directory + "/./policy.bbmodel";
    CHECK(!CheckOutputs({ spelled }, { input, model }, error));
    CHECK(error.find(spelled) != std::string::npos);
    error.clear();
    CHECK(!CheckOutputs({ output, input }, { input, model }, error));
    CHECK(error.find(input) != std::string::npos);
    error.clear();
    CHECK(!CheckOutputs({ output, directory + "/./result.txt" }, { input }, error));
    CHECK(error.find(output) != std::string::npos);
    // It only looks.
    CHECK(Exists(input) && Exists(model) && !Exists(output));
}

// The files of a map a command may read, by the recording's name of it and in lower case.
void TestMapFilePaths() {
    const auto has = [](const std::vector<std::string> &paths, const char *path) {
        return std::find(paths.begin(), paths.end(), path) != paths.end();
    };
    const std::vector<std::string> with = MapFilePaths("maps", "de_infernO", true);
    for (const char *path : { "maps/de_infernO.bsp", "maps/de_infernO.nav", "maps/de_infernO.bbthreat",
             "maps/de_inferno.bsp", "maps/de_inferno.nav", "maps/de_inferno.bbthreat" }) {
        CHECK(has(with, path));
    }

    const std::vector<std::string> without = MapFilePaths("maps", "de_infernO", false);
    CHECK(has(without, "maps/de_inferno.bsp") && has(without, "maps/de_inferno.nav"));
    CHECK(!has(without, "maps/de_infernO.bbthreat") && !has(without, "maps/de_inferno.bbthreat"));
}

} // namespace

int main(int argc, char **argv) {
    const std::string directory = std::string(argc > 1 ? argv[1] : ".") + "/output_check";
    std::error_code error;
    fs::remove_all(directory, error);
    fs::create_directories(directory + "/inner", error);
    TestSpellings(directory);
    TestNotThereYet(directory);
    TestLinks(directory);
    TestCheckOutputs(directory);
    TestMapFilePaths();
    fs::remove_all(directory, error);

    if (g_failures != 0) {
        std::fprintf(stderr, "%d output check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("output check: all checks passed");
    return 0;
}
