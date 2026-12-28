#ifndef CSEXTENDED_OWNER_FILE_H
#define CSEXTENDED_OWNER_FILE_H

#include <cstddef>
#include <string>

// A file that belongs to the server's owner. The module creates it once and never writes to it again.

enum class FileRead { Ok, Missing, Failed };

// Reads at most one byte more than the limit, so that the caller sees when a file is too large. A name that exists but
// cannot be opened, such as a broken link, is a failure and not a missing file.
FileRead ReadOwnerFile(const std::string& path, std::size_t limit, std::string& text, std::string& error);

// Writes a missing file under a temporary name first, so that nobody ever finds half of it.
bool CreateOwnerFile(const std::string& path, const std::string& text, std::string& error);

#endif
