// make -C desktop test: the update check under old IDs (item_updates), and the migrations' renames (migrate). The API,
// the workers and the SD card scan are faked here at link time; the renames happen in a folder under /tmp.

#include "domain/installed.hpp"
#include "domain/installs.hpp"
#include "services/item_updates.hpp"
#include "services/local.hpp"
#include "services/migrate.hpp"
#include "sys/log.hpp"
#include "ui/overlays.hpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace tz;

namespace
{

const std::string kDir = "/tmp/themezer-updates-test";

// what the fake API was asked, a list per request; and what it answers to one item
std::vector<std::vector<outdated::Query>> asked;
std::vector<themezer::Item> (*answer)(const outdated::Query&) = nullptr;

// what the fake scan finds
std::vector<library::Entry> sdEntries;
std::vector<local::Pack> sdPacks;

std::vector<std::pair<std::string, std::string>> queueMoves;

} // namespace

// the SD card (sd.h)
const char* testSd(const char* path)
{
    static thread_local std::string mapped;
    if (!path || std::strncmp(path, "/Themes", 7) != 0)
        return path;
    mapped = kDir + path;
    return mapped.c_str();
}

int testRename(const char* from, const char* to)
{
    const std::string a = testSd(from), b = testSd(to);
    return (rename)(a.c_str(), b.c_str());
}

namespace tz
{
namespace log
{
void info(const char*, ...) {}
} // namespace log
namespace jobs
{
void run(Lane, std::function<void()> work)
{
    work();
}
void post(std::function<void()> done)
{
    done();
}
const CancelToken& leaving()
{
    static const CancelToken token;
    return token;
}
} // namespace jobs
namespace library
{
std::optional<int64_t> builtAt(const std::string&)
{
    return std::nullopt;
}
} // namespace library
namespace themezer
{
std::expected<std::vector<Newer>, Error> checkUpdates(const std::vector<outdated::Query>& queries, const CancelToken&)
{
    std::vector<Newer> out;
    if (queries.empty()) // as the real one: no request
        return out;
    asked.push_back(queries);
    for (const outdated::Query& query : queries)
    {
        for (themezer::Item& item : answer(query))
        {
            if (themezer::answers(query.key, item)) // the real one's filter
                out.push_back({query.key, std::move(item)});
        }
    }
    return out;
}
std::string dateOf(const std::string& iso)
{
    return iso;
}
} // namespace themezer
namespace local
{
Library& Library::get()
{
    static Library library;
    return library;
}
void Library::rescan(std::function<void()> then)
{
    entries_ = sdEntries;
    packs_ = sdPacks;
    if (then)
        then();
}
} // namespace local
namespace installs
{
void moved(const std::string& from, const std::string& to)
{
    queueMoves.emplace_back(from, to);
}
} // namespace installs
namespace installed
{
void moved(const std::vector<std::pair<std::string, std::string>>&) {}
} // namespace installed
namespace ui
{
void toast(std::string, ToastKind) {}
} // namespace ui
} // namespace tz

namespace
{

library::Entry entry(library::Kind kind, std::string path, std::string id, bool v3 = false)
{
    library::Entry one;
    one.kind = kind;
    one.fileName = path.substr(path.rfind('/') + 1);
    one.path = std::move(path);
    one.themezerId = std::move(id);
    one.v3Name = v3;
    one.modified = 1700000000;
    return one;
}

themezer::Item item(themezer::Kind kind, std::string id, std::string name = "", std::string creator = "", int target = -1)
{
    themezer::Item one;
    one.kind = kind;
    one.id = std::move(id);
    one.name = std::move(name);
    one.creator = std::move(creator);
    one.target = target;
    one.downloadUrl = "https://cdn.example/" + one.id;
    one.updatedAt = "2026-11-30";
    return one;
}

bool exists(const std::string& path)
{
    return access(path.c_str(), F_OK) == 0; // mapped by sd.h
}

void make(const std::string& path, const char* text = "x")
{
    FILE* file = fopen(path.c_str(), "wb");
    assert(file);
    std::fputs(text, file);
    std::fclose(file);
}

std::string read(const std::string& path)
{
    FILE* file = fopen(path.c_str(), "rb");
    assert(file);
    char text[16];
    const size_t got = std::fread(text, 1, sizeof text, file);
    std::fclose(file);
    return std::string(text, got);
}

void clear()
{
    const int status = std::system(("rm -rf " + kDir).c_str());
    assert(status == 0);
}

void fresh()
{
    clear();
    mkdir(kDir.c_str(), 0755);
    mkdir("/Themes", 0755);
    mkdir("/Themes/ThemezerNX", 0755);
    asked.clear();
    queueMoves.clear();
}

bool has(const std::vector<outdated::Query>& queries, const std::string& key, const std::string& version)
{
    for (const outdated::Query& query : queries)
    {
        if (query.key == key && query.version == version)
            return true;
    }
    return false;
}

// An old-ID theme loose on the SD card, and a pack folder under an old ID with an old-ID theme (up to date by itself)
// and a current one.
std::vector<themezer::Item> updatesAnswer(const outdated::Query& query)
{
    using themezer::Kind;
    if (query.key == "T25AD")
        return {item(Kind::Themes, "196D9")};
    if (query.key == "P1B18")
    {
        themezer::Item pack = item(Kind::Packs, "1E93C", "Pack", "me");
        pack.themes = {item(Kind::Themes, "AAAA"), item(Kind::Themes, "2222")};
        return {pack};
    }
    // every version is newer than 1: the re-ask for a pack's themes
    if (query.key == "T1111" && query.version == "1")
        return {item(Kind::Themes, "AAAA")};
    if (query.key == "T2222" && query.version == "1")
        return {item(Kind::Themes, "2222")};
    return {};
}

void updates()
{
    using themezer::Kind;
    fresh();
    const std::string loose = "/Themes/Forest by soulsart (Home Menu) (Themezer-25AD).nxtheme";
    const std::string dir = "/Themes/Pack by me (Themezer-1B18)";
    const std::string old = dir + "/A by me (Home Menu) (Themezer-1111).nxtheme";
    const std::string kept = dir + "/B by me (Lockscreen) (Themezer-2222).nxtheme";
    sdEntries = {entry(library::Kind::Theme, loose, "25AD"), entry(library::Kind::Theme, old, "1111"),
                 entry(library::Kind::Theme, kept, "2222")};
    local::Pack pack;
    pack.dir = dir;
    pack.themezerId = "1B18";
    pack.themes = {1, 2};
    sdPacks = {pack};
    local::Library::get().rescan();
    answer = updatesAnswer;

    size_t newer = 0;
    itemupdates::check([&](const std::expected<size_t, themezer::Error>& found) {
        assert(found);
        newer = *found;
    });
    // the pack and the loose theme; the pack's themes are no items of their own
    assert(newer == 2 && itemupdates::count() == 2);

    // the pack's themes that its answer didn't map are asked again at version 1, and only those
    assert(asked.size() == 2);
    assert(has(asked[0], "T25AD", "1700000000000") && has(asked[0], "P1B18", "1700000000000"));
    assert(asked[1].size() == 2 && has(asked[1], "T1111", "1") && has(asked[1], "T2222", "1"));

    // resolvedKeys: an old ID finds its current item, the case not mattering
    const themezer::Item* theme = itemupdates::find(Kind::Themes, "25ad");
    assert(theme && theme->id == "196D9");
    assert(itemupdates::find(Kind::Themes, "196D9") == theme);
    assert(!itemupdates::find(Kind::Splashes, "25AD")); // another kind's key
    const themezer::Item* found = itemupdates::find(Kind::Packs, "1B18");
    assert(found && found->id == "1E93C");
    assert(!itemupdates::find(Kind::Themes, "1111")); // only mapped, not newer by itself
    assert(itemupdates::same("1111", found->themes[0]));

    // folderOf: the pack under its old ID has its folder; the old-ID theme is replaced in place, none moved out
    const auto plans = itemupdates::plan({*found, *theme});
    assert(plans.size() == 2);
    const itemupdates::Plan& packPlan = plans[0];
    assert(packPlan.key == "P1E93C" && packPlan.steps.size() == 2);
    assert(packPlan.steps[0].key == "TAAAA" && packPlan.steps[0].folder == dir);
    assert(packPlan.steps[0].others == std::vector<std::string>{old});
    assert(packPlan.steps[1].key == "T2222" && packPlan.steps[1].others == std::vector<std::string>{kept});
    assert(packPlan.takeOut.empty());
    assert(packPlan.rename.first == dir && packPlan.rename.second == "/Themes/Pack by me (Themezer-1E93C)");
    auto longer = *found;
    longer.themes[0].name.assign(250, 'x');
    const auto tight = itemupdates::plan({longer});
    assert(tight[0].rename.second == "/Themes/Pack (Themezer-1E93C)");
    assert(itemupdates::describe(*found) == "Updated 2026-11-30");
    assert(plans[1].key == "T196D9" && plans[1].steps.size() == 1 &&
           plans[1].steps[0].others == std::vector<std::string>{loose});
}

std::vector<themezer::Item> v3Answer(const outdated::Query& query)
{
    using themezer::Kind;
    assert(query.version == "1");
    if (query.key == "T25AD")
    {
        themezer::Item theme = item(Kind::Themes, "196D9", "Forest", "soulsart", 0);
        theme.layout = "JAG Layout by migush";
        return {theme};
    }
    if (query.key == "S25AD")
        return {item(Kind::Splashes, "1EB6B", "Sky", "me")};
    if (query.key == "T3C") // not the kind asked about
        return {item(Kind::Packs, "3D", "Lake", "me")};
    if (query.key == "T4D")
        return {item(Kind::Themes, "4E", "Moss", "me", 0)};
    return {};
}

void v3Names()
{
    fresh();
    const std::string root = "/Themes/ThemezerNX/";
    const std::string theme = root + "Forest by soulsart (Home Menu-25AD).nxtheme";
    const std::string splash = root + "Sky by me (splash-25AD).bmp";
    const std::string wrongKind = root + "Lake by me (Home Menu-3C).nxtheme";
    const std::string colliding = root + "Moss by me (Home Menu-4D).nxtheme";
    const std::string taken = root + "Moss by me (Home Menu) (Themezer-4E).nxtheme";
    for (const std::string& path : {theme, splash, wrongKind, colliding})
        make(path);
    make(taken, "website");
    sdEntries = {entry(library::Kind::Theme, theme, "25AD", true), entry(library::Kind::Splash, splash, "25AD", true),
                 entry(library::Kind::Theme, wrongKind, "3C", true),
                 entry(library::Kind::Theme, colliding, "4D", true)};
    sdPacks = {};
    local::Library::get().rescan();
    answer = v3Answer;

    std::vector<std::string> finished;
    bool then = false;
    migrate::run({"plain-ids"}, [&](const char* id) { finished.emplace_back(id); }, [&] { then = true; });
    assert(then && finished == std::vector<std::string>{"v3-names"});
    assert(asked.size() == 1 && asked[0].size() == 4);

    // the same old ID as a theme and as a splash: each by its letter
    assert(!exists(theme) && exists(root + "Forest by soulsart (Home Menu) (Themezer-196D9).nxtheme"));
    assert(!exists(splash) && exists(root + "Sky by me (Themezer-1EB6B).bmp"));
    // answered as another kind: stays
    assert(exists(wrongKind) && !exists(root + "Lake by me (Themezer-3D)"));
    // a file of that name there already: both stay as they are
    assert(exists(colliding) && read(taken) == "website");
    assert(queueMoves.size() == 2);
    for (const auto& [from, to] : queueMoves)
        assert(from != colliding && from != wrongKind);
}

void packGrowth()
{
    using themezer::Kind;
    fresh();
    const std::string root = "/Themes/ThemezerNX/";
    const std::string dir = root + "A by B (1B18)";
    const std::string title(50, 'P');
    const std::string to = root + names::packFolder(title, "Artist", "1E93C");
    const std::string old = dir + "/A by B (Home Menu-25AD).nxtheme";
    const std::string suffix = " by A (Home Menu) (Themezer-BC).nxtheme";
    const std::string leaf = "/" + std::string(210 - dir.size() - 1 - suffix.size(), 'x') + suffix;
    assert(dir.size() + leaf.size() == 210 && to.size() + leaf.size() == 274);
    mkdir(dir.c_str(), 0755);
    make(old);
    make(dir + leaf, "unchanged");
    sdEntries = {entry(library::Kind::Theme, old, "25AD", true), entry(library::Kind::Theme, dir + leaf, "BC")};
    local::Pack pack;
    pack.dir = dir;
    pack.themezerId = "1B18";
    pack.themes = {0, 1};
    pack.v3Name = true;
    sdPacks = {pack};
    local::Library::get().rescan();
    answer = [](const outdated::Query& query) -> std::vector<themezer::Item> {
        if (query.key == "P1B18")
            return {item(Kind::Packs, "1E93C", std::string(50, 'P'), "Artist")};
        return v3Answer(query);
    };
    migrate::run({"plain-ids"}, [](const char*) {}, [] {});
    assert(exists(dir + "/Forest by soulsart (Home Menu) (Themezer-196D9).nxtheme"));
    assert(!exists(to) && read(dir + leaf) == "unchanged");

    // A skipped v3 file, or one whose new name was already taken, still travels with the folder.
    for (const std::string id : {"3C", "4D"})
    {
        fresh();
        mkdir(dir.c_str(), 0755);
        const auto longOld = dir + "/" + std::string(135, 'x') + " by me (Home Menu-" + id + ").nxtheme";
        const auto taken = dir + "/Moss by me (Home Menu) (Themezer-4E).nxtheme";
        make(longOld, "previous");
        make(taken, "existing");
        sdEntries = {entry(library::Kind::Theme, longOld, id, true), entry(library::Kind::Theme, taken, "4E")};
        local::Library::get().rescan();
        migrate::run({"plain-ids"}, [](const char*) {}, [] {});
        assert(!exists(to) && read(longOld) == "previous" && read(taken) == "existing");
    }

    // Hidden descendants outside the scan count too. Unknown entry types block growth.
    fresh();
    mkdir(dir.c_str(), 0755);
    const std::string hidden = "/.other";
    mkdir((dir + hidden).c_str(), 0755);
    const std::string exact = hidden + "/" + std::string(names::kMaxFinal - to.size() - hidden.size() - 1, 'z');
    make(dir + exact, "fits");
    make(dir + exact + "x", "over");
    assert(!migrate::renamePack(dir, to) && read(dir + exact + "x") == "over");
    assert(unlink((dir + exact + "x").c_str()) == 0);
    const std::string special = dir + hidden + "/pipe";
    assert(mkfifo(testSd(special.c_str()), 0600) == 0);
    assert(!migrate::renamePack(dir, to) && exists(special));
    assert(unlink(special.c_str()) == 0);
    assert(migrate::renamePack(dir, to) && read(to + exact) == "fits");
    std::puts("pack migration: unchanged, skipped, colliding and hidden entries checked before growth");
}

void plainIds()
{
    fresh();
    const std::string theme = "/Themes/Forest by soulsart (Home Menu, JAG Layout by migush) (Themezer-T1E93D).nxtheme";
    const std::string splash = "/Themes/X by y (Themezer-S19CE2).bmp";
    const std::string dir = "/Themes/Pack by me (Themezer-P1E93C)";
    const std::string inPack = dir + "/A by me (Home Menu) (Themezer-T1111).nxtheme";
    const std::string plain = "/Themes/C by me (Themezer-1A).nxtheme";
    const std::string colliding = "/Themes/D by me (Themezer-T2B).nxtheme";
    const std::string taken = "/Themes/D by me (Themezer-2B).nxtheme";
    mkdir(dir.c_str(), 0755);
    for (const std::string& path : {theme, splash, inPack, plain, colliding})
        make(path);
    make(taken, "website");
    sdEntries = {entry(library::Kind::Theme, theme, "1E93D"), entry(library::Kind::Splash, splash, "19CE2"),
                 entry(library::Kind::Theme, inPack, "1111"), entry(library::Kind::Theme, plain, "1A"),
                 entry(library::Kind::Theme, colliding, "2B")};
    local::Pack pack;
    pack.dir = dir;
    pack.themezerId = "1E93C";
    pack.themes = {2};
    sdPacks = {pack};
    local::Library::get().rescan();

    std::vector<std::string> finished;
    migrate::run({"v3-names"}, [&](const char* id) { finished.emplace_back(id); }, [] {});
    assert(finished == std::vector<std::string>{"plain-ids"});
    assert(asked.empty()); // nothing to ask

    // one letter off, the rest as it was; the file in the folder before the folder
    const std::string plainTheme = "/Themes/Forest by soulsart (Home Menu, JAG Layout by migush) (Themezer-1E93D).nxtheme";
    const std::string plainSplash = "/Themes/X by y (Themezer-19CE2).bmp";
    const std::string plainDir = "/Themes/Pack by me (Themezer-1E93C)";
    const std::string plainInPack = plainDir + "/A by me (Home Menu) (Themezer-1111).nxtheme";
    assert(exists(plainTheme) && !exists(theme));
    assert(exists(plainSplash) && !exists(splash));
    assert(exists(plainInPack) && !exists(dir));
    assert(exists(plain));
    assert(exists(colliding) && read(taken) == "website");
    assert(queueMoves.size() == 4);

    // again, on what the first run left: nothing to rename
    sdEntries = {entry(library::Kind::Theme, plainTheme, "1E93D"), entry(library::Kind::Splash, plainSplash, "19CE2"),
                 entry(library::Kind::Theme, plainInPack, "1111"), entry(library::Kind::Theme, plain, "1A"),
                 entry(library::Kind::Theme, colliding, "2B"), entry(library::Kind::Theme, taken, "2B")};
    sdPacks[0].dir = plainDir;
    local::Library::get().rescan();
    queueMoves.clear();
    finished.clear();
    migrate::run({"v3-names"}, [&](const char* id) { finished.emplace_back(id); }, [] {});
    assert(finished == std::vector<std::string>{"plain-ids"} && queueMoves.empty());
    assert(exists(plainTheme) && exists(plainSplash) && exists(plainInPack) && exists(plain) && exists(colliding) &&
           read(taken) == "website");
}

// A pack's folder and a theme's with a name the console can't make files in (names::ascii): found by their IDs as
// before, their updates go to Themezer-NX's ASCII-named folders, and the old folder isn't renamed.
std::vector<themezer::Item> unicodeAnswer(const outdated::Query& query)
{
    using themezer::Kind;
    if (query.key == "P2132E")
    {
        themezer::Item pack = item(Kind::Packs, "2132E", "\u5361\u63D0\u5E0C\u5A05Cartethyia", "Floating_Dreams");
        pack.themes = {item(Kind::Themes, "2132F", "Cartethyia", "Floating_Dreams", 0)};
        return {pack};
    }
    if (query.key == "T1F3A8")
        return {item(Kind::Themes, "1F3A8", "Black Clover \U0001F340", "IAmSoGood", 0)};
    if (query.key == "S19D09")
        return {item(Kind::Splashes, "19D09", "\u9ED1\u7816\u4E86", "Soos")};
    return {};
}

void unicodeFolders()
{
    using themezer::Kind;
    fresh();
    const std::string dir = "/Themes/ThemezerNX/\u5361\u63D0\u5E0C\u5A05Cartethyia by Floating_Dreams (Themezer-2132E)";
    const std::string inPack = dir + "/Cartethyia by Floating_Dreams (Home Menu) (Themezer-2132F).nxtheme";
    const std::string loose = "/Themes/\uC6B0\uB9AC/Black Clover by IAmSoGood (Home Menu) (Themezer-1F3A8).nxtheme";
    const std::string splash = "/Themes/\u58C1\u7EB8/\u9ED1\u7816\u4E86 by Soos (Themezer-19D09).bmp";
    sdEntries = {entry(library::Kind::Theme, inPack, "2132F"), entry(library::Kind::Theme, loose, "1F3A8"),
                 entry(library::Kind::Splash, splash, "19D09")};
    local::Pack pack;
    pack.dir = dir;
    pack.themezerId = "2132E";
    pack.themes = {0};
    sdPacks = {pack};
    local::Library::get().rescan();
    answer = unicodeAnswer;
    size_t newer = 0;
    itemupdates::check([&](const std::expected<size_t, themezer::Error>& found) {
        assert(found);
        newer = *found;
    });
    assert(newer == 3);

    const themezer::Item* found = itemupdates::find(Kind::Packs, "2132E");
    const themezer::Item* theme = itemupdates::find(Kind::Themes, "1F3A8");
    const themezer::Item* picture = itemupdates::find(Kind::Splashes, "19D09");
    assert(found && theme && picture);
    const auto plans = itemupdates::plan({*found, *theme, *picture});
    assert(plans.size() == 3);
    assert(plans[0].steps.size() == 1 && plans[0].steps[0].others == std::vector<std::string>{inPack});
    assert(plans[0].steps[0].folder == "/Themes/ThemezerNX/_Cartethyia by Floating_Dreams (Themezer-2132E)");
    assert(plans[0].rename.first.empty());
    assert(plans[1].steps.size() == 1 && plans[1].steps[0].others == std::vector<std::string>{loose});
    assert(plans[1].steps[0].folder == "/Themes/ThemezerNX");
    assert(plans[1].steps[0].file.path(plans[1].steps[0].folder) ==
           "/Themes/ThemezerNX/Black Clover _ by IAmSoGood (Home Menu) (Themezer-1F3A8).nxtheme");
    assert(plans[2].steps.size() == 1 && plans[2].steps[0].folder == "/Themes/ThemezerNX/Splashes");
    assert(plans[2].steps[0].file.path(plans[2].steps[0].folder) ==
           "/Themes/ThemezerNX/Splashes/_ by Soos (Themezer-19D09).bmp");

    // Reuse a custom folder for this ID. A deep pack gets one compact destination for every member.
    sdPacks[0].dir = "/Themes/Custom (Themezer-2132E)";
    local::Library::get().rescan();
    const auto custom = itemupdates::plan({*found});
    assert(custom.size() == 1 && custom[0].steps[0].folder == sdPacks[0].dir && custom[0].rename.first.empty());
    const std::string tag = " (Themezer-2132E)";
    const std::string parent = "/Themes/ThemezerNX/";
    const std::string existing = parent + std::string(175 - parent.size() - tag.size(), 'p') + tag;
    auto member = item(Kind::Themes, "2132F", "N", "A", 0);
    member.packId = found->id;
    member.packName = found->name;
    member.packCreator = found->creator;
    const auto path = member.fileName().path(existing, 99);
    assert(existing.size() == 175 && path.size() + 5 == 229);
    assert(mkdir(existing.c_str(), 0755) == 0);
    make(path, "old");
    sdEntries = {entry(library::Kind::Theme, path, "2132F")};
    sdPacks[0].dir = existing;
    local::Library::get().rescan();
    auto mixed = *found;
    mixed.themes = {member, item(Kind::Themes, "21330", "M", "B", 4)};
    const auto standalone = itemupdates::plan({member});
    assert(member.packPath(existing) == existing && mixed.packPath(existing) == existing);
    const auto together = itemupdates::plan({mixed});
    assert(standalone.size() == 1 && standalone[0].steps.size() == 1 && standalone[0].steps[0].others.size() == 1);
    assert(together.size() == 1 && together[0].steps.size() == 2);
    assert(standalone[0].steps[0].folder.empty() && standalone[0].steps[0].others.front() == path);
    assert(together[0].steps[0].folder == existing && together[0].steps[1].folder == existing);

    // The base name fits even though copy 99 would not. Only an actual overrun
    // of the replacement budget should redirect the whole update.
    const std::string compact = "/Themes/ThemezerNX/Pack (Themezer-2132E)";
    mixed.themes[1].id = "0123456789ABCDEF";
    assert(mixed.themes[1].fileName().path(existing, 99).empty());
    assert(mixed.packPath(existing) == existing);
    assert(itemupdates::plan({mixed})[0].steps[1].folder == existing);
    const auto longer = parent + std::string(184 - parent.size() - tag.size(), 'p') + tag;
    sdPacks[0].dir = longer;
    sdEntries[0].path = member.fileName().path(longer);
    local::Library::get().rescan();
    assert(mixed.themes[1].fileName().path(longer).empty());
    assert(mixed.packPath(longer) == compact);
    const auto moved = itemupdates::plan({mixed});
    assert(moved.size() == 1 && moved[0].steps.size() == 2);
    assert(moved[0].steps[0].folder == compact && moved[0].steps[1].folder == compact);
    assert(moved[0].steps[0].others == std::vector<std::string>{sdEntries[0].path} && read(path) == "old");
    assert(moved[0].steps[1].others.empty());
    std::puts("pack placement: 175-byte folder kept for fitting members, shared fallback when one cannot fit");

    sdPacks[0].dir = "/Themes/" + std::string(185, 'p') + " (Themezer-2132E)";
    local::Library::get().rescan();
    auto deepPack = *found;
    deepPack.themes.push_back(item(Kind::Themes, "21330", std::string(300, 'x'), "Artist", 4));
    const auto deep = itemupdates::plan({deepPack});
    assert(deep.size() == 1 && deep[0].steps.size() == 2 && deep[0].rename.first.empty());
    for (const auto& step : deep[0].steps)
    {
        assert(step.folder == "/Themes/ThemezerNX/Pack (Themezer-2132E)");
        const auto path = step.file.path(step.folder);
        assert(!path.empty() && path.size() + 5 <= 240);
    }
}

} // namespace

int main()
{
    updates();
    v3Names();
    packGrowth();
    plainIds();
    unicodeFolders();
    clear();
    std::puts("updates: old IDs mapped, a pack's folder and themes under old IDs, NX 3 names by kind letter, plain IDs, "
              "collisions kept, folders with names the console can't use avoided");
    return 0;
}
