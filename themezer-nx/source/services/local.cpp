#include "services/local.hpp"

#include "domain/names.hpp"
#include "domain/installs.hpp"
#include "sys/files.hpp"
#include "sys/jobs.hpp"

#include <unistd.h>

#include <algorithm>
#include <memory>
#include <unordered_map>
#include <utility>

namespace tz::local
{

namespace
{

std::string key(library::Kind kind, const std::string& id)
{
    return std::string(kind == library::Kind::Splash ? "s:" : "t:") + id;
}

} // namespace

bool inPack(const library::Entry& entry)
{
    const std::string root = library::kRoot;
    const std::string_view dir = std::string_view(entry.path).substr(0, entry.path.rfind('/'));
    return dir != root && dir != root + "/ThemezerNX";
}

Library& Library::get()
{
    static Library library;
    return library;
}

void Library::rescan(std::function<void()> then)
{
    if (then)
        after_.push_back(std::move(then));
    // one scan at a time; a change while it runs scans again after it
    if (scanning_)
    {
        again_ = true;
        return;
    }
    scanning_ = true;
    jobs::run(jobs::Lane::Images, [] {
        std::shared_ptr<std::vector<library::Entry>> found;
        try
        {
            found = std::make_shared<std::vector<library::Entry>>(library::scan());
        }
        catch (const std::bad_alloc&)
        {
            // not scanning any more, so the next rescan (back on the SD card) tries again; what follows waits for it
            jobs::post([] { Library::get().scanning_ = false; });
            throw; // jobs logs it
        }
        jobs::post([found] {
            Library& library = Library::get();
            // what was read of the entries already, kept for the ones still there and the same: a file put in place of
            // another of its size (a splash's update) is a new one
            for (library::Entry& entry : *found)
            {
                if (const library::Entry* known = library.find(entry.path);
                    known && known->infoRead && known->size == entry.size && known->modified == entry.modified)
                    entry = *known;
            }
            library.entries_ = std::move(*found);
            library.reading_.clear();
            library.scanned_ = true;
            library.scanning_ = false;
            library.index();
            if (library.again_)
            {
                library.again_ = false;
                library.rescan();
            }
            else
            {
                // what was asked to follow the scan, which a rescan from it adds to again
                const auto after = std::exchange(library.after_, {});
                for (const auto& then : after)
                    then();
            }
        });
    });
}

void Library::index()
{
    ids_.clear();
    packs_.clear();
    std::unordered_map<std::string, size_t> byDir;
    for (size_t i = 0; i < entries_.size(); ++i)
    {
        const library::Entry& entry = entries_[i];
        if (!entry.themezerId.empty())
            ids_.insert(key(entry.kind, entry.themezerId));
        if (entry.kind != library::Kind::Theme)
            continue;
        if (!inPack(entry))
            continue;
        std::string dir = entry.path.substr(0, entry.path.rfind('/'));
        const auto [at, added] = byDir.try_emplace(dir, packs_.size());
        if (added)
        {
            Pack pack;
            const std::string folder = dir.substr(dir.rfind('/') + 1);
            if (names::Parts parts; names::parseFolder(folder, parts))
            {
                pack.name = parts.name;
                pack.author = parts.author;
                pack.themezerId = parts.id;
                pack.v3Name = parts.v3Name;
            }
            else
            {
                pack.name = folder;
            }
            pack.dir = std::move(dir);
            packs_.push_back(std::move(pack));
        }
        Pack& pack = packs_[at->second];
        pack.themes.push_back(i);
        pack.size += entry.size;
        pack.modified = std::max(pack.modified, entry.modified);
    }
    ++generation_;
}

void Library::wantInfo(size_t index)
{
    if (index >= entries_.size())
        return;
    if (entries_[index].infoRead || !reading_.insert(entries_[index].path).second)
        return;
    jobs::run(jobs::Lane::Images, [entry = entries_[index]]() mutable {
        library::readInfo(entry);
        jobs::post([entry = std::move(entry)] {
            Library& library = Library::get();
            library.reading_.erase(entry.path);
            for (library::Entry& known : library.entries_)
            {
                if (known.path == entry.path)
                {
                    known = entry;
                    ++library.generation_;
                    break;
                }
            }
        });
    });
}

std::expected<void, themezer::Error> Library::remove(size_t index)
{
    if (index >= entries_.size())
        return std::unexpected(themezer::storageError("library index"));
    if (!library::remove(entries_[index]))
        return std::unexpected(themezer::storageError(entries_[index].path));
    entries_.erase(entries_.begin() + static_cast<long>(index));
    this->index();
    return {};
}

const library::Entry* Library::find(const std::string& path) const
{
    for (const library::Entry& entry : entries_)
    {
        if (entry.path == path)
            return &entry;
    }
    return nullptr;
}

const library::Entry* Library::findItem(library::Kind kind, const std::string& id) const
{
    for (const library::Entry& entry : entries_)
    {
        if (entry.kind == kind && !id.empty() && entry.themezerId == id)
            return &entry;
    }
    return nullptr;
}

const Pack* Library::findPackById(const std::string& id) const
{
    for (const Pack& pack : packs_)
    {
        if (!id.empty() && pack.themezerId == id)
            return &pack;
    }
    return nullptr;
}

const Pack* Library::findPack(const std::string& dir) const
{
    for (const Pack& pack : packs_)
    {
        if (pack.dir == dir)
            return &pack;
    }
    return nullptr;
}

const library::Entry* Library::cover(const Pack& pack) const
{
    const library::Entry* first = nullptr;
    for (size_t index : pack.themes)
    {
        if (index >= entries_.size())
            continue;
        if (entries_[index].target == 0)
            return &entries_[index];
        if (!first)
            first = &entries_[index];
    }
    return first;
}

std::expected<void, themezer::Error> Library::removePack(std::string dir)
{
    const Pack* pack = findPack(dir);
    if (!pack)
        return std::unexpected(themezer::storageError(dir));
    std::optional<themezer::Error> error;
    std::vector<size_t> gone;
    for (size_t index : pack->themes)
    {
        if (library::remove(entries_[index]))
            gone.push_back(index);
        else
            error = themezer::storageError(entries_[index].path);
    }
    // the folder stays, not an error, when something else is in it (a .part, a .old, the player's own file)
    if (auto removed = files::removeFolder(dir); !removed)
        error = removed.error();
    std::sort(gone.rbegin(), gone.rend());
    for (size_t index : gone)
        entries_.erase(entries_.begin() + static_cast<long>(index));
    index();
    if (error)
        return std::unexpected(*error);
    return {};
}

const library::Entry* Library::member(const Pack& pack, const std::string& id) const
{
    for (size_t index : pack.themes)
    {
        if (index < entries_.size() && !id.empty() && entries_[index].themezerId == id)
            return &entries_[index];
    }
    return nullptr;
}

bool Library::has(const themezer::Item& item) const
{
    if (item.kind == themezer::Kind::Packs)
        return !item.id.empty() && !item.themes.empty() && std::any_of(packs_.begin(), packs_.end(), [&](const Pack& pack) {
            return pack.themezerId == item.id &&
                   std::all_of(item.themes.begin(), item.themes.end(),
                               [&](const themezer::Item& theme) { return member(pack, theme.id) != nullptr; });
        });
    const auto kind = item.kind == themezer::Kind::Splashes ? library::Kind::Splash : library::Kind::Theme;
    return ids_.count(key(kind, item.id)) > 0;
}

PackDownload::PackDownload(const themezer::Item& pack, std::vector<int> chosen, bool save)
    : themes(pack.themes), chosen_(std::move(chosen)), save_(save)
{
    const Library& library = Library::get();
    const Pack* existing = library.findPackById(pack.id);
    // Keep an existing ASCII pack together. If a member really cannot fit, report
    // the failure instead of silently starting a second folder with the same ID.
    if (save)
    {
        folder_ = existing && names::ascii(existing->dir) ? existing->dir : pack.packPath("");
        existing = library.findPack(folder_);
    }
    for (int index : chosen_)
    {
        const auto& theme = themes[static_cast<size_t>(index)];
        const library::Entry* entry = nullptr;
        if (!save)
            entry = library.findItem(library::Kind::Theme, theme.id);
        else if (existing)
            entry = library.member(*existing, theme.id);
        there_.push_back(entry ? entry->path : "");
    }
}

PackDownload::Result PackDownload::run(const CancelToken& token, net::Progress& progress,
                                       const std::function<void(int, const std::string&)>& status) const
{
    Result result;
    for (size_t i = 0; i < chosen_.size(); ++i)
    {
        const auto& theme = themes[static_cast<size_t>(chosen_[i])];
        progress.received = 0;
        progress.total = 0;
        status(static_cast<int>(i), theme.name);
        std::string path = there_[i];
        std::expected<void, themezer::Error> done;
        if (!path.empty() && !installs::exists(path))
            path.clear();
        if (path.empty() && save_)
        {
            auto saved = themezer::downloadInto(theme.downloadUrl, folder_, theme.fileName(), token, &progress);
            if (saved)
                path = *saved;
            else
                done = std::unexpected(saved.error());
        }
        else if (path.empty())
        {
            path = installs::temporaryPath(theme);
            if (!installs::exists(path))
                done = themezer::download(theme.downloadUrl, path, token, &progress);
        }
        if (!done)
        {
            if (done.error().kind == themezer::ErrorKind::Cancelled)
            {
                result.cancelled = true;
                break;
            }
            if (result.failed++ == 0)
                result.firstError = done.error();
            continue;
        }
        result.done.emplace_back(chosen_[i], path);
    }
    return result;
}

} // namespace tz::local
