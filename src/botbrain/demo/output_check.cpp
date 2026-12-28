#include "output_check.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <system_error>

namespace cse::botbrain::demo {

namespace {

namespace fs = std::filesystem;

// Names in the file system's own characters: on Windows not all of them have a
// place in a std::string.
using Letter = fs::path::value_type;
using Name = fs::path::string_type;

// A to Z for a to z and the other way round; anything else as it is.
Letter OtherCase(Letter letter) {
    if (letter >= Letter('a') && letter <= Letter('z')) {
        return static_cast<Letter>(letter - Letter('a') + Letter('A'));
    }

    if (letter >= Letter('A') && letter <= Letter('Z')) {
        return static_cast<Letter>(letter - Letter('A') + Letter('a'));
    }

    return letter;
}

bool EqualButForCase(const Name &left, const Name &right) {
    return std::equal(left.begin(), left.end(), right.begin(), right.end(),
        [](Letter one, Letter other) { return one == other || one == OtherCase(other); });
}

// Whether a file or folder that is there is found by its name in other case too.
// False without an answer when the name has no letters or the file is not there.
bool TryOtherCase(const fs::path &path, bool &found) {
    std::error_code error;
    Name name = path.filename().native();
    std::transform(name.begin(), name.end(), name.begin(), OtherCase);
    if (name == path.filename().native() || !fs::exists(path, error)) {
        return false;
    }

    found = fs::equivalent(path, path.parent_path() / name, error) && !error;
    return true;
}

// Whether names in this folder that differ only in case are one, without
// writing to it: tried on a file in it, or in an empty one on the folders above.
bool IgnoresCase(const fs::path &folder) {
    bool found = false;
    std::error_code error;
    for (fs::directory_iterator entry(folder, error); !error && entry != fs::directory_iterator();
         entry.increment(error)) {
        if (TryOtherCase(entry->path(), found)) {
            return found;
        }
    }

    for (fs::path path = folder; path.has_relative_path(); path = path.parent_path()) {
        if (TryOtherCase(path, found)) {
            return found;
        }
    }

    return false;
}

// Where writing to a path that leads to no file would make one.
fs::path Resolve(fs::path path) {
    // As many as systems follow; more are a circle.
    constexpr int MaxLinks = 40;
    std::error_code error;
    for (int link = 0; link < MaxLinks && fs::is_symlink(fs::symlink_status(path, error)); link++) {
        const fs::path target = fs::read_symlink(path, error);
        if (error) {
            break;
        }

        // An absolute target replaces the folder.
        path = path.parent_path() / target;
    }

    const fs::path absolute = fs::absolute(path, error);
    if (error) {
        return path;
    }

    const fs::path canonical = fs::weakly_canonical(absolute, error);
    return error ? absolute.lexically_normal() : canonical;
}

} // namespace

bool SameFile(const std::string &left, const std::string &right) {
    if (left.empty() || right.empty()) {
        return false;
    }

    const fs::path leftPath(left);
    const fs::path rightPath(right);
    std::error_code error;
    const bool hasLeft = fs::exists(leftPath, error);
    const bool hasRight = fs::exists(rightPath, error);
    if (hasLeft && hasRight) {
        const bool same = fs::equivalent(leftPath, rightPath, error);
        if (!error) {
            return same;
        }
    }

    const fs::path leftFile = Resolve(leftPath);
    const fs::path rightFile = Resolve(rightPath);
    if (leftFile == rightFile) {
        return true;
    }

    // One that is there and one that is not are two, whatever their names.
    const fs::path folder = leftFile.parent_path();
    return hasLeft == hasRight && EqualButForCase(leftFile.filename().native(), rightFile.filename().native())
        && fs::equivalent(folder, rightFile.parent_path(), error) && !error
        && (leftFile.filename() == rightFile.filename() || IgnoresCase(folder));
}

bool CheckOutputs(const std::vector<std::string> &outputs, const std::vector<std::string> &inputs,
    std::string &error) {
    for (std::size_t index = 0; index < outputs.size(); index++) {
        const std::string &output = outputs[index];
        for (const std::string &input : inputs) {
            if (SameFile(output, input)) {
                error = "cannot write " + output + ": this command reads it" + (output == input ? "" : " as " + input);
                return false;
            }
        }

        for (std::size_t other = 0; other < index; other++) {
            if (SameFile(output, outputs[other])) {
                error = "cannot write " + outputs[other] + " and " + output + ": they are the same file";
                return false;
            }
        }
    }

    return true;
}

} // namespace cse::botbrain::demo
