#include "scenes/images.hpp"

#include "sys/log.hpp"
#include "gfx/renderer.hpp"
#include "sys/jobs.hpp"
#include "sys/lock.hpp"
#include "sys/net.hpp"

#include <switch.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <utility>
#include <vector>

namespace tz::scenes
{

namespace
{

// pictures kept, the least recently used going first: about 120 thumbnails, or 40 in album mode, whose memory
// runs out with more: an HD picture then fails to decode or to become a texture
constexpr size_t kKeepBytes = 48 * 1024 * 1024;
constexpr size_t kKeepBytesApplet = 12 * 1024 * 1024; // with gfx's spare textures, as much as 16 MB was
constexpr size_t kKeepPlaceholders = 320;
// Hard caps on textures, kept every frame: in album mode the GPU ran out (GL error 0x505) at about 20 MB of pictures
// with 190 of them and 200 text lines live, the heap 60 MB free. What wasn't drawn in the last few frames goes first.
constexpr size_t kMaxPictures = 120, kMaxPicturesApplet = 32;
constexpr size_t kMaxPlaceholdersApplet = 96;
constexpr uint64_t kRecentFrames = 2; // drawn in the last frames, it's on the screen, however slow they were

bool applet()
{
    return appletGetAppletType() == AppletType_LibraryApplet;
}
constexpr float kStillWanted = 2.5f; // seconds: a picture not looked at since is skipped when its turn comes
// a card that's only flashing past, the grid scrolling fast, isn't worth downloading for
constexpr float kSettle = 0.12f;

// When each picture was last looked at, for the worker to skip those scrolled past.
Lock wantedLock;
std::unordered_map<std::string, float> wanted;

void want(const std::string& url, float now)
{
    std::lock_guard held(wantedLock);
    wanted[url] = now;
}

bool stillWanted(const std::string& url, float now)
{
    std::lock_guard held(wantedLock);
    auto it = wanted.find(url);
    return it != wanted.end() && now - it->second < kStillWanted;
}

} // namespace

Images& images()
{
    static Images instance;
    return instance;
}

std::shared_ptr<gfx::Picture> Images::get(const std::string& url)
{
    if (url.empty())
        return nullptr;
    return load(url, [url] {
        net::Response response = net::get(url, nullptr, nullptr, 30);
        const std::string safeUrl = url.substr(0, url.find_first_of("?#"));
        if (!response.ok())
        {
            log::warn("Picture %.80s: curl %d, HTTP %ld: %s", safeUrl.c_str(), response.curlCode, response.status,
                      response.error.c_str());
            return static_cast<SDL_Surface*>(nullptr);
        }
        SDL_Surface* surface = gfx::decodeImage(response.body.data(), response.body.size());
        if (!surface)
        {
            log::warn("Picture %.80s: %zu bytes of %s didn't decode: %s", safeUrl.c_str(), response.body.size(),
                      response.contentType.c_str(), SDL_GetError());
            // it came but didn't decode: a big one may not have had the memory (a network error makes no room)
            jobs::post([] { scenes::images().makeRoom(); });
        }
        return surface;
    });
}

std::shared_ptr<gfx::Picture> Images::load(const std::string& key, std::function<SDL_Surface*()> make)
{
    const float now = gfx::time();
    Entry& entry = pictures_[key];
    if (now - entry.used > 0.25f)
        entry.seen = now;
    entry.used = now;
    entry.drawnFrame = frame_;
    // a picture that didn't come is tried again, a while later
    if (entry.failed && now - entry.failedAt > 4)
        entry.failed = false;
    if (entry.picture || entry.failed)
        return entry.picture;
    want(key, now);
    if (entry.requested || now - entry.seen < kSettle)
        return nullptr;
    entry.requested = true;
    // out of memory after this must not leave the picture asked for for good, nor a surface (perhaps the full screen's
    // pixels) taken: each step lets go of what it holds and clears requested
    try
    {
        jobs::run(jobs::Lane::Images, [key, make = std::move(make)] {
            if (!stillWanted(key, gfx::time()))
            {
                jobs::post([key] {
                    auto& images = scenes::images();
                    if (auto it = images.pictures_.find(key); it != images.pictures_.end())
                        it->second.requested = false;
                });
                return;
            }
            SDL_Surface* surface = nullptr;
            try
            {
                surface = make();
            }
            catch (const std::bad_alloc&)
            {
                log::error("Picture: out of memory while making it");
            }
            try
            {
                jobs::post([key, surface] { scenes::images().loaded(key, surface); });
            }
            catch (const std::bad_alloc&)
            {
                gfx::freeSurface(surface); // perhaps the full screen's pixels, taken until freed
                throw;
            }
        });
    }
    catch (const std::bad_alloc&)
    {
        entry.requested = false;
        throw;
    }
    return nullptr;
}

// A picture made on the worker, on the main thread: its texture, or a failure tried again later.
void Images::loaded(const std::string& key, SDL_Surface* surface)
{
    auto it = pictures_.find(key);
    if (it == pictures_.end())
    {
        gfx::freeSurface(surface);
        return;
    }
    Entry& entry = it->second;
    const bool decoded = surface != nullptr;
    try
    {
        const std::string safeKey = key.substr(0, key.find_first_of("?#"));
        if (!decoded)
        {
            log::warn("Picture %.80s: not loaded (why is logged above)", safeKey.c_str());
            ++failures_;
        }
        // room first: off-screen textures go before a new one is made (this entry, still requested, stays)
        keepCaps(gfx::time(), false);
        entry.requested = false;
        // fromSurface takes the surface, also when it runs out of memory
        entry.picture = gfx::Picture::fromSurface(std::exchange(surface, nullptr));
        // no texture is a failure too, tried again later, not downloaded again the next frame
        if (decoded && !entry.picture)
        {
            log::warn("Picture %.80s: no texture", safeKey.c_str());
            ++failures_;
            tight_ = true;
            makeRoom();
        }
        entry.failed = !entry.picture;
        entry.failedAt = gfx::time();
    }
    catch (const std::bad_alloc&)
    {
        gfx::freeSurface(surface); // null once fromSurface has it
        if (auto again = pictures_.find(key); again != pictures_.end())
        {
            again->second.requested = false;
            again->second.failed = true;
            again->second.failedAt = gfx::time();
        }
        throw; // jobs::drain logs it
    }
}

void Images::forget(const std::string& key)
{
    if (auto it = pictures_.find(key); it != pictures_.end() && !it->second.requested)
        pictures_.erase(it);
}

std::shared_ptr<gfx::Picture> Images::placeholder(const std::string& thumbHash)
{
    if (thumbHash.empty())
        return nullptr;
    Entry& entry = placeholders_[thumbHash];
    entry.used = gfx::time();
    entry.drawnFrame = frame_;
    // one that didn't come (no texture: the GPU was full) is tried again a while later, as pictures are
    if (entry.failed && entry.used - entry.failedAt > 10)
        entry.failed = false;
    if (!entry.picture && !entry.failed)
    {
        entry.picture = gfx::Picture::fromSurface(gfx::thumbHashSurface(thumbHash));
        entry.failed = !entry.picture;
        entry.failedAt = entry.used;
        tight_ = tight_ || entry.failed;
    }
    return entry.picture;
}

void Images::makeRoom()
{
    roomUntil_ = gfx::time() + 3;
}

void Images::keepCaps(float now, bool tight)
{
    const bool room = tight || now < roomUntil_;
    const auto bytes = [](const Entry& entry) {
        return entry.picture ? static_cast<size_t>(entry.picture->width()) * entry.picture->height() * 4 : 0;
    };
    // Lets go of the least recently drawn of those not drawn in the last frames and not being made, until the map
    // has no more than keepBytes in pictures and keepCount pictures.
    const auto sweep = [&](std::unordered_map<std::string, Entry>& map, size_t keepBytes, size_t keepCount) {
        size_t total = 0, count = 0;
        for (const auto& [key, entry] : map)
        {
            total += bytes(entry);
            count += entry.picture != nullptr;
        }
        if (total <= keepBytes && count <= keepCount)
            return;
        std::vector<std::pair<float, std::string>> byAge;
        for (const auto& [key, entry] : map)
        {
            if (frame_ - entry.drawnFrame > kRecentFrames && !entry.requested)
                byAge.emplace_back(entry.used, key);
        }
        std::sort(byAge.begin(), byAge.end());
        for (size_t i = 0; i < byAge.size() && (total > keepBytes || count > keepCount); ++i)
        {
            auto it = map.find(byAge[i].second);
            total -= bytes(it->second);
            count -= it->second.picture != nullptr;
            map.erase(it);
        }
    };
    // a full-screen picture as soon as it's off the screen, so the full screen's texture is free for the next one
    for (auto it = pictures_.begin(); it != pictures_.end();)
    {
        const auto& picture = it->second.picture;
        if (picture && picture->width() * picture->height() > 640 * 360 && frame_ - it->second.drawnFrame > kRecentFrames &&
            !it->second.requested)
            it = pictures_.erase(it);
        else
            ++it;
    }
    const bool album = applet();
    // every frame: the hard caps, and all but what's on the screen when room is wanted
    sweep(pictures_, room ? 0 : SIZE_MAX, room ? 0 : album ? kMaxPicturesApplet : kMaxPictures);
    sweep(placeholders_, SIZE_MAX, room ? 0 : album ? kMaxPlaceholdersApplet : kKeepPlaceholders);
}

void Images::tick()
{
    ++frame_; // before this frame draws: what it draws is marked with it
    const float now = gfx::time();
    // a texture didn't fit on the GPU: let go of every picture off the screen, so the retry has room
    keepCaps(now, std::exchange(tight_, false));
    if (now - lastSweep_ < 1)
        return;
    lastSweep_ = now;
    {
        // keys not looked at for a while, which the worker would skip anyway
        std::lock_guard held(wantedLock);
        std::erase_if(wanted, [now](const auto& seen) { return now - seen.second >= kStillWanted; });
    }
    // once a second, the byte budget, sparing what was drawn in the last second
    const auto bytes = [](const Entry& entry) {
        return entry.picture ? static_cast<size_t>(entry.picture->width()) * entry.picture->height() * 4 : 0;
    };
    size_t total = 0;
    for (const auto& [key, entry] : pictures_)
        total += bytes(entry);
    const size_t keepBytes = applet() ? kKeepBytesApplet : kKeepBytes;
    if (total <= keepBytes)
        return;
    std::vector<std::pair<float, std::string>> byAge;
    for (const auto& [key, entry] : pictures_)
    {
        if (now - entry.used > 1 && !entry.requested)
            byAge.emplace_back(entry.used, key);
    }
    std::sort(byAge.begin(), byAge.end());
    for (size_t i = 0; i < byAge.size() && total > keepBytes; ++i)
    {
        auto it = pictures_.find(byAge[i].second);
        total -= bytes(it->second);
        pictures_.erase(it);
    }
}

void Images::clear()
{
    pictures_.clear();
    placeholders_.clear();
    std::lock_guard held(wantedLock);
    wanted.clear();
}

} // namespace tz::scenes
