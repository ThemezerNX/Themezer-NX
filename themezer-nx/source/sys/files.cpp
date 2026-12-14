#include "sys/files.hpp"

#include "services/updates.hpp"
#include <dirent.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <string>

namespace tz::files
{
std::expected<void, themezer::Error> write(const std::string& path, std::span<const uint8_t> bytes)
{
    const std::string part = path + ".part";
    unsigned before = themezer::fsResult();
    FILE* file = std::fopen(part.c_str(), "wb");
    if (!file)
    {
        const auto error = themezer::storageError(part, errno, "open", before); // i18n: English
        unlink(part.c_str());
        return std::unexpected(error);
    }
    before = themezer::fsResult();
    const size_t written = std::fwrite(bytes.data(), 1, bytes.size(), file);
    const int writeError = errno;
    const int closed = std::fclose(file);
    const int failure = written != bytes.size() ? writeError : errno;
    if (written != bytes.size() || closed != 0)
    {
        // i18n: English
        auto error = themezer::storageError(path, failure, written != bytes.size() ? "write" : "close", before);
        unlink(part.c_str()); // after: its own result mustn't stand for the write's
        return std::unexpected(std::move(error));
    }
    return updates::replace(part, path);
}

std::expected<void, themezer::Error> removeFolder(const std::string& path)
{
    if (rmdir(path.c_str()) == 0)
        return {};
    const int code = errno;
    if (DIR* dir = opendir(path.c_str()))
    {
        bool empty = true;
        while (const dirent* entry = readdir(dir))
        {
            if (std::string_view name = entry->d_name; name != "." && name != "..")
            {
                empty = false;
                break;
            }
        }
        closedir(dir);
        if (!empty)
            return {};
    }
    return std::unexpected(themezer::storageError(path, code, "remove")); // i18n: English
}
}
