// The themes and splash screens on the SD card: .nxtheme files and Hekate splashes (720x1280 .bmp) anywhere in
// /Themes, where NXThemes Installer finds them. Nothing about them is kept between starts: the files are what's known.

#pragma once

#include <SDL2/SDL.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tz::library
{

enum class Kind : uint8_t
{
    Theme,
    Splash,
};

struct Entry
{
    Kind kind = Kind::Theme;
    std::string path; // "/Themes/ThemezerNX/Name by Author (Home Menu-1E93D).nxtheme"
    std::string fileName;
    uint64_t size = 0;
    int64_t modified = 0; // when the file last changed: when it came, for a download
    // From the file name when Themezer or Themezer-NX gave it (see names), else from the theme's info.json (readInfo),
    // else the file name.
    std::string name;
    std::string author;
    int target = -1;         // themes: the part of the HOME Menu (themezer::targetLabel), -1 when not known yet
    std::string layout;      // themes: the layout it's made with, from info.json
    std::string themezerId;  // the item's ID on Themezer: the file name's, else its info.json Id's (see scan)
    bool v3Name = false;     // named as Themezer-NX 3 named it (see names::Parts)
    std::string folder;      // the folder it's in under /Themes, for a pack's themes: "Pixel Forest by soulsart"
    std::string errorDetail; // archive or image validation failure, including the path
    bool infoRead = false;
    std::string fingerprint; // splashes: to know the one Hekate has, which is a copy
};

constexpr const char* kRoot = "/Themes";

// The files in /Themes and its folders (not the ones starting with '.'): the names and parts their file names give.
// Opened only for a theme whose name has no ID, and only a zip: Themezer's builds say their ID in their info.json.
// Blocks: for a worker.
std::vector<Entry> scan();
// Reads a theme's info.json for its name, author and part. Blocks. False when the file can't be read.
bool readInfo(Entry& entry);
// When Themezer built an .nxtheme, in Unix milliseconds: the end of the Id in its info.json ("Themezer:<ID>:<ms>").
// Nothing for a file that isn't a zip (Themezer's are), has no such Id, or can't be read. Blocks: for a worker.
std::optional<int64_t> builtAt(const std::string& path);
// The picture: a theme's background, or the splash turned to lie as the screen shows it, no wider than maxWidth. With
// cover, exactly maxWidth by maxWidth * 9 / 16, cut at the middle as a 16:9 box shows it: every picture of a size
// then reuses the same textures (gfx/texture's spares) instead of making ones of its own size. Any thread. nullptr
// when there's none; none is then set when the file has no picture to show at all (not a theme archive, none in it),
// as opposed to one that couldn't be read or didn't decode, perhaps for want of memory.
SDL_Surface* readPreview(const Entry& entry, int maxWidth, bool cover = false, bool* none = nullptr);
// At the start, before the heap is in pieces: the pixels a covered preview is decoded into, kept for good.
void reserveDecodePixels();
bool remove(const Entry& entry);

// A file's size and the CRC-32 of its start, which tell files apart without reading them whole; empty when it isn't
// there.
std::string fingerprint(const std::string& path);


} // namespace tz::library
