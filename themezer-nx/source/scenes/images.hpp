// The previews the screens show: downloaded and decoded on the images worker as they're looked at, kept while they're
// used, and the ThumbHash placeholders that stand in for them meanwhile.

#pragma once

#include "gfx/texture.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace tz::scenes
{

class Images
{
public:
    // The picture at url when it's in; asked for otherwise, and nullptr until it comes.
    std::shared_ptr<gfx::Picture> get(const std::string& url);
    // The same for a picture make makes, on the images worker: one from the SD card, say. key tells them apart.
    std::shared_ptr<gfx::Picture> load(const std::string& key, std::function<SDL_Surface*()> make);
    // Lets go of a picture, for one whose file is gone.
    void forget(const std::string& key);
    // The blurry placeholder of a ThumbHash.
    std::shared_ptr<gfx::Picture> placeholder(const std::string& thumbHash);
    // Once a frame: lets go of what hasn't been looked at for a while when there's a lot.
    void tick();
    // For a big picture coming (full screen): for the next few seconds only what's on the screen is kept.
    void makeRoom();
    // Pictures that didn't download, decode or become a texture so far.
    size_t failures() const { return failures_; }
    // Pictures and placeholders kept with a texture: with the app's icons, what gfx counts as pictures.
    size_t cachedPictures() const { return withTexture(pictures_); }
    size_t cachedPlaceholders() const { return withTexture(placeholders_); }
    // Pictures drawn this frame that haven't come yet, or failed and wait to be tried again: a placeholder or nothing
    // on the screen in their place.
    size_t coming() const
    {
        size_t count = 0;
        for (const auto& [key, entry] : pictures_)
            count += entry.drawnFrame == frame_ && !entry.picture;
        return count;
    }
    void clear();

private:
    struct Entry
    {
        std::shared_ptr<gfx::Picture> picture;
        bool requested = false;
        bool failed = false;
        float used = 0;
        float seen = 0; // when it came on screen, this time
        float failedAt = 0;
        uint64_t drawnFrame = 0; // the frame it was last drawn in (frame_)
    };
    std::unordered_map<std::string, Entry> pictures_;
    std::unordered_map<std::string, Entry> placeholders_;
    // The hard caps, and all but what's on the screen when tight or while room is wanted.
    void keepCaps(float now, bool tight);
    void loaded(const std::string& key, SDL_Surface* surface);
    static size_t withTexture(const std::unordered_map<std::string, Entry>& map)
    {
        size_t count = 0;
        for (const auto& [key, entry] : map)
            count += entry.picture != nullptr;
        return count;
    }
    bool tight_ = false; // a texture failed: the next tick lets go of all it can
    float roomUntil_ = 0;
    size_t failures_ = 0;
    uint64_t frame_ = 0; // ticks: frames
    float lastSweep_ = 0;
};

Images& images();

} // namespace tz::scenes
