#pragma once

#include "services/themezer.hpp"
#include <span>

namespace tz::files
{
// Complete and close a sibling temporary file before replacing the final name.
std::expected<void, themezer::Error> write(const std::string& path, std::span<const uint8_t> bytes);
// Removes an empty folder. One with something still in it stays, and that isn't an error (libnx's rmdir doesn't say
// ENOTEMPTY); an empty one that can't go is, with errno in its detail.
std::expected<void, themezer::Error> removeFolder(const std::string& path);
}
