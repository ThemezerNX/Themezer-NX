// The files inside a .nxtheme: a zip, as Themezer makes them, or a SARC, Yaz0-compressed or not, as SwitchThemeInjector
// makes them.

#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace tz::archive
{

enum class Failure : uint8_t
{
    Missing,     // the archive hasn't got the file
    Broken,      // not a zip or SARC it can read, or the file larger than maxSize: the same next time
    Unreadable,  // the SD card's open or read failed: may work next time
    OutOfMemory, // zlib's: may work next time
};

struct Error
{
    std::string message; // a diagnostic, for the log
    Failure kind;

    // the same answer every time, for the same file
    bool lasting() const { return kind == Failure::Missing || kind == Failure::Broken; }
};

using Result = std::expected<std::vector<uint8_t>, Error>;

// The bytes of the file called name in the archive at path (the name's case doesn't matter), or why not when the
// archive can't be read, hasn't got it, or has it larger than maxSize: what it says of its files isn't trusted.
Result readFile(const std::string& path, std::string_view name, size_t maxSize);

// The same, from an archive in memory.
Result readFile(const std::vector<uint8_t>& archive, std::string_view name, size_t maxSize);

} // namespace tz::archive
