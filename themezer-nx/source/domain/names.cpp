#include "domain/names.hpp"

#include <algorithm>
#include <cctype>

namespace tz::names
{

namespace
{

constexpr int kTargets = 7;
// in themezer::targetLabel's order: Themezer's names for the parts in its file names, and Themezer-NX's own
constexpr const char* kThemezerParts[kTargets] = {"Home Menu",     "Lockscreen", "All Apps", "Settings",
                                                  "Player Select", "User Page",  "News"};
constexpr const char* kOldParts[kTargets] = {"Home Menu",     "Lock Screen", "All Apps", "Settings",
                                             "Player Select", "User Page",   "News"};

bool alnum(std::string_view text)
{
    return !text.empty() &&
           std::all_of(text.begin(), text.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)); });
}

std::string_view stem(std::string_view name)
{
    const size_t dot = name.rfind('.');
    return dot == std::string_view::npos ? name : name.substr(0, dot);
}

// "<name> by <author>": the last " by " parts them, as a name may have one of its own
void nameAndAuthor(std::string_view text, Parts& parts)
{
    const size_t by = text.rfind(" by ");
    if (by == std::string_view::npos)
    {
        parts.name = text;
        parts.author.clear();
        return;
    }
    parts.name = text.substr(0, by);
    parts.author = text.substr(by + 4);
}

// The last " (…)" text ends in: what's inside, and where it starts.
bool lastGroup(std::string_view text, std::string_view& inside, size_t& start)
{
    if (text.size() < 4 || text.back() != ')')
        return false;
    start = text.rfind(" (");
    if (start == std::string_view::npos)
        return false;
    inside = text.substr(start + 2, text.size() - start - 3);
    return true;
}

std::string_view withoutCopies(std::string_view text)
{
    std::string_view inside;
    size_t start = 0;
    while (lastGroup(text, inside, start) && !inside.empty() &&
           inside.find_first_not_of("0123456789") == std::string_view::npos)
        text = text.substr(0, start);
    return text;
}

std::string lower(std::string_view text)
{
    std::string out(text);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// Called after stripping any copy numbers, before looking for IDs in user-supplied text.
size_t remoteMarker(std::string_view text)
{
    std::string_view inside;
    size_t start = 0;
    return lastGroup(text, inside, start) && lower(inside) == "themezer remote install" ? start : std::string_view::npos;
}

// The character starting at text[at], at moved past it; a byte that doesn't start one in UTF-8 is 0xFFFD.
char32_t nextCharacter(std::string_view text, size_t& at)
{
    const auto lead = static_cast<unsigned char>(text[at++]);
    if (lead < 0x80)
        return lead;
    const int more = lead >= 0xC2 && lead < 0xE0   ? 1
                     : lead >= 0xE0 && lead < 0xF0 ? 2
                     : lead >= 0xF0 && lead < 0xF5 ? 3
                                                   : 0;
    if (more == 0)
        return 0xFFFD;
    char32_t c = lead & (0x3F >> more);
    for (int i = 0; i < more; ++i)
    {
        if (at >= text.size() || (static_cast<unsigned char>(text[at]) & 0xC0) != 0x80)
            return 0xFFFD;
        c = (c << 6) | (static_cast<unsigned char>(text[at++]) & 0x3F);
    }
    return c < 0x80 ? 0xFFFD : c; // ASCII written long isn't let through as itself
}

// Combining accents: "e" and U+0301 is "é" written in two
bool isMark(char32_t c)
{
    return c >= 0x300 && c < 0x370;
}

// What a character outside ASCII is in ASCII: a Latin letter without its accent, a dash, a quote, a space, fullwidth
// punctuation; empty when there's none.
std::string_view asAscii(char32_t c)
{
    // U+00C0 to U+017F, 16 a line: '*' is two letters (below), '_' none
    constexpr std::string_view kLatin = "AAAAAA*CEEEEIIII" // U+00C0
                                        "DNOOOOOxOUUUUY**" // U+00D0
                                        "aaaaaa*ceeeeiiii" // U+00E0
                                        "dnooooo_ouuuuy*y" // U+00F0
                                        "AaAaAaCcCcCcCcDd" // U+0100
                                        "DdEeEeEeEeEeGgGg" // U+0110
                                        "GgGgHhHhIiIiIiIi" // U+0120
                                        "Ii**JjKkkLlLlLlL" // U+0130
                                        "lLlNnNnNnnNnOoOo" // U+0140
                                        "Oo**RrRrRrSsSsSs" // U+0150
                                        "SsTtTtTtUuUuUuUu" // U+0160
                                        "UuUuWwYyYZzZzZzs"; // U+0170
    switch (c)
    {
    case 0xC6: return "AE";
    case 0xDE: return "TH";
    case 0xDF: return "ss";
    case 0xE6: return "ae";
    case 0xFE: return "th";
    case 0x132: return "IJ";
    case 0x133: return "ij";
    case 0x152: return "OE";
    case 0x153: return "oe";
    case 0x2026: return "...";
    case 0xA0: case 0x202F: case 0x3000: return " ";
    case 0x2018: case 0x2019: case 0x201A: case 0x201B: case 0x2032: return "'";
    case 0x201C: case 0x201D: case 0x201E: case 0x201F: case 0x2033: return "\""; // which goes, as '"' does
    default: break;
    }
    constexpr std::string_view kPrintable =
        "!\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~";
    if (c >= 0xC0 && c < 0x180)
    {
        const std::string_view letter = kLatin.substr(c - 0xC0, 1);
        return letter == "_" ? std::string_view() : letter;
    }
    if (c >= 0x2010 && c <= 0x2015) // hyphens and dashes
        return "-";
    if (c >= 0x2000 && c <= 0x200A) // spaces
        return " ";
    if (c >= 0xFF01 && c <= 0xFF5E) // fullwidth "！" to "～"
        return kPrintable.substr(c - 0xFF01, 1);
    return {};
}
} // namespace

bool ascii(std::string_view text)
{
    return std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

bool hex(std::string_view text)
{
    return !text.empty() &&
           std::all_of(text.begin(), text.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); });
}

int target(std::string_view label)
{
    for (int part = 0; part < kTargets; ++part)
    {
        if (label == kThemezerParts[part] || label == kOldParts[part])
            return part;
    }
    return -1;
}

bool remoteInstall(std::string_view fileName)
{
    // idInFileName also takes stems and folder names. A dot in a title isn't an extension.
    const auto rest = fileName.ends_with(')') ? fileName : stem(fileName);
    return remoteMarker(withoutCopies(rest)) != std::string_view::npos;
}

std::optional<FileId> idInFileName(std::string_view fileName)
{
    fileName = fileName.substr(fileName.find_last_of("/\\") + 1);
    if (remoteInstall(fileName))
        return std::nullopt;
    const std::string lowered = lower(fileName);
    std::optional<FileId> found;
    for (size_t at = lowered.find("(themezer-"); at != std::string::npos; at = lowered.find("(themezer-", at + 1))
    {
        const size_t end = lowered.find(')', at);
        if (end == std::string::npos)
            break;
        std::string id = lowered.substr(at + 10, end - at - 10);
        if (!id.empty() && std::string_view("tsp").find(id.front()) != std::string::npos)
            id.erase(0, 1);
        if (!hex(id))
            continue;
        std::transform(id.begin(), id.end(), id.begin(), [](unsigned char c) { return std::toupper(c); });
        found = FileId{std::move(id), at > 0 && fileName[at - 1] == ' ' ? at - 1 : at, end + 1};
    }
    return found;
}

bool fromThemezer(std::string_view fileName)
{
    fileName = fileName.substr(fileName.find_last_of("/\\") + 1);
    if (idInFileName(fileName))
        return true;
    Parts parts;
    return (parseFile(fileName, parts) && !parts.id.empty()) ||
           lower(fileName).find("(themezer remote install)") != std::string::npos;
}

bool parseFile(std::string_view fileName, Parts& parts)
{
    parts = {};
    std::string_view rest = withoutCopies(stem(fileName));
    std::string_view inside;
    size_t start = 0;
    bool themezers = false;
    if (const auto marker = remoteMarker(rest); marker != std::string_view::npos)
    {
        themezers = true;
        rest = rest.substr(0, marker);
    }
    else if (auto id = idInFileName(rest))
    {
        themezers = true;
        parts.id = id->id;
        rest = rest.substr(0, id->start);
    }
    // Themezer-NX's: "(Home Menu-1E93D)", "(splash-1EB6B)", "(remote-splash-<Quick ID>)"
    if (!themezers && lastGroup(rest, inside, start))
    {
        std::string_view id;
        int part = -1;
        if (inside.starts_with("remote-splash-"))
            id = inside.substr(14);
        else if (inside.starts_with("splash-"))
            id = inside.substr(7);
        else if (const size_t dash = inside.find('-');
                 dash != std::string_view::npos && (part = target(inside.substr(0, dash))) >= 0)
            id = inside.substr(dash + 1);
        if (alnum(id))
        {
            parts.id = id;
            parts.v3Name = true;
            parts.target = part;
            nameAndAuthor(rest.substr(0, start), parts);
            return true;
        }
    }
    // the part, with the layout after a comma, ending what's left: "(Home Menu, Chainsaw Layout by KKerim)". A
    // layout's name can have brackets and commas of its own: the group is found by the part's name, the last one.
    size_t best = std::string_view::npos;
    int part = -1;
    for (int t = 0; t < kTargets; ++t)
    {
        for (const char* label : {kThemezerParts[t], kOldParts[t]})
        {
            const std::string alone = std::string(" (") + label + ")";
            const std::string withLayout = std::string(" (") + label + ", ";
            size_t at = std::string_view::npos;
            if (rest.ends_with(alone))
                at = rest.size() - alone.size();
            else if (rest.ends_with(")"))
                at = rest.rfind(withLayout);
            if (at != std::string_view::npos && (best == std::string_view::npos || at > best))
            {
                best = at;
                part = t;
            }
        }
    }
    if (best != std::string_view::npos)
    {
        parts.target = part;
        rest = rest.substr(0, best);
    }
    else if (!themezers)
    {
        return false;
    }
    nameAndAuthor(rest, parts);
    return true;
}

bool parseFolder(std::string_view folder, Parts& parts)
{
    parts = {};
    // Themezer's zip unpacked, "(Themezer-1E93C)", or "(Themezer-P1E93C)" from before its IDs stopped overlapping:
    // the ID says it, with or without an author
    if (auto tag = idInFileName(folder))
    {
        nameAndAuthor(folder.substr(0, tag->start), parts);
        parts.id = tag->id;
        return true;
    }
    // Themezer-NX 3's "(1E93C)": Themezer's IDs are hex, and its packs' names have an author, so "My themes (cafe)" is
    // someone's own folder
    std::string_view inside;
    size_t start = 0;
    if (!lastGroup(folder, inside, start))
        return false;
    nameAndAuthor(folder.substr(0, start), parts);
    if (!hex(inside) || parts.author.empty())
    {
        parts = {};
        return false;
    }
    parts.id = inside;
    parts.v3Name = true;
    return true;
}

std::string safe(std::string_view name)
{
    std::string out;
    bool space = true;    // none at the start
    bool dropped = false; // the last character had no ASCII form: a run of them is one "_"
    for (size_t at = 0; at < name.size();)
    {
        const char32_t c = nextCharacter(name, at);
        const std::string_view plain = c < 0x80 ? std::string_view(name).substr(at - 1, 1) : asAscii(c);
        if (plain.empty() && c >= 0x80 && !isMark(c))
        {
            if (!dropped)
                out += '_';
            dropped = true;
            space = false;
            continue;
        }
        dropped = false;
        for (const char p : plain)
        {
            const auto byte = static_cast<unsigned char>(p);
            if (byte < 0x20 || byte == 0x7F || p == ' ')
            {
                if (!space)
                    out += ' ';
                space = true;
                continue;
            }
            if (std::string_view("\\~#*{}/:?\"<>|").find(p) != std::string_view::npos)
                continue;
            out += p;
            space = false;
        }
    }
    // FAT drops dots and spaces at a name's end, and a dot first hides a file from the scan
    while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
        out.pop_back();
    const size_t first = out.find_first_not_of(". ");
    return first == std::string::npos ? std::string() : out.substr(first);
}

std::string File::path(const std::string& folder, unsigned copy, bool fresh) const
{
    if (folder.empty() || !ascii(folder) || (!id.empty() && !hex(id)))
        return {};
    std::string suffix;
    if (!splash && target >= 0 && target < kTargets)
        suffix = std::string(" (") + kThemezerParts[target] + ")";
    suffix += id.empty() ? " (Themezer Remote Install)" : " (Themezer-" + id + ")";
    if (copy > 1)
        suffix += " (" + std::to_string(copy) + ")";
    suffix += splash ? ".bmp" : ".nxtheme";

    const size_t fixed = folder.size() + std::string_view("/ by ").size() + suffix.size();
    // A short staging name replaces the extension with .part. That's three bytes
    // shorter for a theme and one byte longer for a splash.
    const size_t limit = fresh ? kMaxPath - (splash ? 1 : 0) : kMaxFinal;
    if (fixed + 2 > limit)
        return {};
    std::string title = safe(name), creator = safe(author);
    if (title.empty())
        title = "_";
    if (creator.empty())
        creator = "_";
    // Keep a short title or author whole. When both are long they share the remaining space.
    const size_t room = limit - fixed;
    const size_t titleBytes = std::min(title.size(), room - std::min(creator.size(), room / 2));
    title.resize(titleBytes);
    creator.resize(std::min(creator.size(), room - titleBytes));
    while (title.back() == ' ')
        title.pop_back();
    while (creator.back() == ' ')
        creator.pop_back();
    return folder + "/" + title + " by " + creator + suffix;
}

std::string shortPackFolder(std::string_view id)
{
    return "Pack (Themezer-" + std::string(id) + ")";
}

std::string packPath(const std::string& existing, std::string_view name, std::string_view author, std::string_view id,
                     const std::vector<File>& members)
{
    if (!hex(id) || members.empty())
        return {};
    // Numbered copies are considered only when the worker actually encounters a collision.
    const auto fits = [&](const std::string& folder) {
        return std::all_of(members.begin(), members.end(), [&](const File& member) {
            return !member.path(folder).empty();
        });
    };
    if (fits(existing))
        return existing;
    const std::string root = "/Themes/ThemezerNX/";
    if (existing.empty() || !ascii(existing))
    {
        const std::string folder = root + packFolder(name, author, id);
        if (fits(folder))
            return folder;
    }
    const std::string shortPath = root + shortPackFolder(id);
    return fits(shortPath) ? shortPath : std::string();
}

std::string plainId(std::string_view name)
{
    const auto tag = idInFileName(name);
    if (!tag)
        return std::string(name);
    // the tag's own bracket: the start idInFileName gives takes in the space before it
    const size_t open = name.rfind('(', tag->end - 1);
    const char letter = static_cast<char>(std::tolower(static_cast<unsigned char>(name[open + 10])));
    if (std::string_view("tsp").find(letter) == std::string_view::npos)
        return std::string(name);
    return std::string(name.substr(0, open)) + "(Themezer-" + tag->id + ")" + std::string(name.substr(tag->end));
}

std::string packFolder(std::string_view name, std::string_view author, std::string_view id)
{
    return safe(name) + " by " + safe(author) + " (Themezer-" + std::string(id) + ")";
}

} // namespace tz::names
