// What the names of theme and splash files say, Themezer's and the ones older versions of Themezer-NX gave them, and
// the names for downloads.
//
//   Themezer:     "<name> by <author> (<part>[, <layout>]) (Themezer-1E93D).nxtheme",
//                 "<name> by <author> (Themezer-1EB6B).bmp", a pack's zip "<name> by <author> (Themezer-1E93C).zip";
//                 before its IDs stopped overlapping, with their Quick ID's letter: "Themezer-T1E93D", "-S", "-P";
//                 remote installs end in "(Themezer Remote Install)", downloads from before publishing in the part
//   Themezer-NX 3: "<name> by <author> (<part>-1E93D).nxtheme", "<name> by <author> (splash-1EB6B).bmp",
//                 "(remote-splash-<Quick ID>)", a pack's folder "<name> by <author> (1E93C)"
//
// The names Themezer-NX writes have no letter (plainId).

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tz::names
{

struct FileId
{
    std::string id;
    size_t start, end;
};
std::optional<FileId> idInFileName(std::string_view fileName);
bool fromThemezer(std::string_view fileName);
// A trailing remote marker takes precedence over any catalogue ID in the title or author.
bool remoteInstall(std::string_view fileName);

struct Parts
{
    std::string name;
    std::string author;
    int target = -1; // themes: the part of the HOME Menu (themezer::targetLabel), -1 when the name doesn't say
    std::string id;  // the item's ID on Themezer ("1E93D", without a Quick ID's letter); empty when it has none
    // named as Themezer-NX 3 named it, not as Themezer does: its ID can be one from before Themezer's IDs changed
    bool v3Name = false;
};

// A theme's or splash's file name, with its extension. False when it's none of these names.
bool parseFile(std::string_view fileName, Parts& parts);
// A pack's folder: Themezer's zip unpacked, "<name> by <author> (Themezer-1E93C)" (or "Themezer-P1E93C"), or
// Themezer-NX 3's "(1E93C)".
bool parseFolder(std::string_view folder, Parts& parts);
// Whether the text is ASCII only, as a path on the SD card must be for the console to make something in it (safe).
bool ascii(std::string_view text);
// Whether the text is hex digits, as Themezer's IDs are; false for none.
bool hex(std::string_view text);
// The part of the HOME Menu a name says: "Home Menu", "Lockscreen" (Themezer's), "Lock Screen" (Themezer-NX's)…; -1.
int target(std::string_view label);

// What the SD card can't hold in a name left out, its spaces single, no dot first, commas kept. ASCII only: the console
// can't make or open most names with other characters (2001-0001), so an accent goes ("é" is "e"), dashes, quotes and
// fullwidth punctuation are their ASCII ones, and a run of characters with no ASCII form (Chinese, Korean, Cyrillic,
// emoji) is one "_".
std::string safe(std::string_view name);

// The Switch rejected a 262-byte SD path. Until the exact limit is known, count the whole
// absolute path. Normally leave space for the longer of ".part" and ".old".
constexpr size_t kMaxPath = 240;
constexpr size_t kMaxFinal = kMaxPath - std::string_view(".part").size();

// The catalogue fields that go on the card. The layout stays in the theme and on its details screen.
struct File
{
    std::string name, author;
    int target = -1;
    std::string id; // empty for remote installs
    bool splash = false;

    // Empty when even the fixed parts and one character each of title and author won't fit.
    // A fresh download can stage with .part in place of the extension. By default
    // leave room to append the suffixes used for replacements and recovery.
    std::string path(const std::string& folder, unsigned copy = 1, bool fresh = false) const;
};

// A shared folder for all members. A very deep or long path gets a stable folder by pack ID.
std::string shortPackFolder(std::string_view id);
std::string packPath(const std::string& existing, std::string_view name, std::string_view author, std::string_view id,
                     const std::vector<File>& members);
std::string packFolder(std::string_view name, std::string_view author, std::string_view id);
// A file's or folder's name (not a path) with the letter dropped from its Themezer ID: "(Themezer-T1E93D)" is
// "(Themezer-1E93D)", the rest of the name as it was. A name without one, or with a remote install's "R" code (not an
// ID), comes back as it is.
std::string plainId(std::string_view name);

} // namespace tz::names
