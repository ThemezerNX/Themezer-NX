// Themezer's catalogue of Switch packs, themes and splash screens, through its GraphQL API. The calls block: they run
// on a worker.

#pragma once

#include "core/strings.hpp"
#include "domain/outdated.hpp"
#include "domain/names.hpp"
#include "domain/error.hpp"
#include "sys/jobs.hpp"
#include "sys/net.hpp"

#include <expected>
#include <cerrno>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>
#ifdef __SWITCH__
#include <switch.h>
#endif

namespace tz::themezer
{

enum class Kind : uint8_t
{
    Packs,
    Themes,
    Splashes,
};

constexpr char idLetter(Kind kind)
{
    return kind == Kind::Packs ? 'P' : kind == Kind::Splashes ? 'S' : 'T';
}

// The parts of the HOME Menu a theme is for, in the API's order.
constexpr int kTargetCount = 7;
const char* targetLabel(int target); // as the website names it: "Home Menu", or "Unknown"
int targetFromApi(const char* name); // -1 when unknown

enum class Sort : uint8_t
{
    Trending,
    Created,
    Updated,
    Downloads,
    Saves,
    Count,
};
// A sort and its direction in the website's words: "Most downloaded", "Oldest first"...
const char* sortLabel(Sort sort, bool ascending);

struct Preview
{
    std::string hd;
    std::string thumb;
    std::string thumbHash; // base64
};

// A pack, a theme or a splash screen. A pack has its themes; a theme in a pack knows the pack.
struct Item
{
    Kind kind = Kind::Themes;
    std::string id;
    std::string name;
    std::string creator;
    std::string description;
    std::string createdAt; // ISO 8601
    std::string updatedAt;
    std::string downloadUrl;
    int downloads = 0;
    int saves = 0;
    int target = -1; // themes: the part of the HOME Menu
    std::string layout; // themes: "<layout> by <its creator>" as the server puts it in the file name, empty without one
    Preview preview;
    std::vector<Item> themes; // packs
    std::string packId;
    std::string packName;
    std::string packCreator;
    // A remote install (a temporary ID for a file somewhere else): only its name, author, date, target and download.
    bool remote = false;

    names::File fileName() const
    {
        return {name, creator, target, remote ? std::string() : id, kind == Kind::Splashes};
    }

    // Decide once for the whole pack, including members already on the card. A single
    // theme opened outside the pack only has its own metadata.
    std::string packPath(const std::string& existing) const
    {
        if (kind != Kind::Packs)
            return names::packPath(existing, packName, packCreator, packId, {fileName()});
        std::vector<names::File> members;
        for (const Item& theme : themes)
        {
            if (!theme.id.empty() && !theme.downloadUrl.empty())
                members.push_back(theme.fileName());
        }
        return names::packPath(existing, name, creator, id, members);
    }
};

// Whether an item answers the question asked by this key ("T1E93D"): its kind is the key's letter. The canonical ID
// wins over the letter, so "P1E93D" can be answered with a theme, which isn't what was asked about.
inline bool answers(const std::string& key, const Item& item)
{
    return key.front() == idLetter(item.kind);
}

struct Query
{
    Kind kind = Kind::Packs;
    int target = -1; // themes: one part of the HOME Menu, or -1 for all
    std::optional<bool> inPack; // themes: only those in a pack, only those that aren't, or all
    Sort sort = Sort::Trending;
    bool ascending = false;
    std::string search;
    int page = 1;
    int limit = 24;
};

struct Page
{
    std::vector<Item> items;
    int page = 1;
    int pageCount = 1;
    int itemCount = 0;
};

// What went wrong, in words for the user, and a detail for the log.
struct Error
{
    std::string message; // in the player's language
    std::string detail;
    ErrorKind kind = ErrorKind::Server;
    std::string english; // the message in English, for the log and the report to the developers
};

// An error with its message translated (trf()) and kept in English. tools/i18n.py takes english as a text to translate.
template <class... Args>
Error trError(const char* english, ErrorKind kind, std::string detail, const Args&... args)
{
    // i18n: English (the caller's literal is the key)
    return {trf(english, args...), std::move(detail), kind, format(english, {std::string_view(args)...})};
}

Error connectionError(const net::Response& response);

// libnx's last result from the SD card on this thread. Only a failing call there sets it, and not one libnx refuses
// before asking the card (a name with broken UTF-8, too long), so a step's own is the one that changed during it.
inline unsigned fsResult()
{
#ifdef __SWITCH__
    return fsdevGetLastResult();
#else
    return 0;
#endif
}

// The path, the step that failed and why, for the log and the report: errno, and the SD card's own result when the
// step set it (fsBefore: fsResult() before the step), which tells apart what errno doesn't (a file in use, a damaged
// card).
inline Error storageError(const std::string& path, int code = errno, const char* step = nullptr,
                          std::optional<unsigned> fsBefore = std::nullopt)
{
    const unsigned result = fsResult();
    char why[64];
    // i18n: English
    std::snprintf(why, sizeof(why), fsBefore && result != *fsBefore ? " (%s%serrno %d, fs 0x%x)" : " (%s%serrno %d)",
                  step ? step : "", step ? ": " : "", code, result);
    return trError(code == ENOSPC ? "The SD card is full." : "Couldn't access the file on the SD card.",
                   code == ENOSPC ? ErrorKind::NoSpace : ErrorKind::Storage, path + why);
}

std::expected<Page, Error> fetchPage(const Query& query, const CancelToken& token);
std::expected<Item, Error> lookupId(const std::string& id, const CancelToken& token,
                                    std::optional<Kind> localKind = std::nullopt);
// A newer item and the original request key. Themezer can answer a pre-catalog ID ("P25AD") with its current ID
// ("196D9").
struct Newer
{
    std::string asked;
    Item item;
};
// The items of these that Themezer has a newer version of, in the order asked (packs with their themes); one asked as
// two IDs, an old and its current one, comes twice. The first request that fails fails the check, as a half answer would
// pass for the whole.
std::expected<std::vector<Newer>, Error> checkUpdates(const std::vector<outdated::Query>& queries,
                                                      const CancelToken& token);
// Downloads an item's file to path (its folder made first).
std::expected<void, Error> download(const std::string& url, const std::string& path, const CancelToken& token,
                                    net::Progress* progress);
// The catalogue supplies the name even when the response suggests a different one.
std::expected<std::string, Error> downloadInto(const std::string& url, const std::string& folder,
                                               const names::File& file, const CancelToken& token,
                                               net::Progress* progress);

// Refit the name in the real folder. Only the known copies may be replaced.
std::expected<std::string, Error> placeUpdate(const std::string& staged, const std::string& folder,
                                              const names::File& file, const std::vector<std::string>& others,
                                              std::vector<std::string>& replaced);

// The date of an ISO 8601 time: "2026-10-21".
std::string dateOf(const std::string& iso);

} // namespace tz::themezer
