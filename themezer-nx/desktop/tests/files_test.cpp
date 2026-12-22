// make -C desktop test: the SD card's riskiest file steps. updates::replace and its recovery after a power cut,
// files::write, what NXThemes Installer is handed (installs), and the installed record's pending, record and dropped
// steps (installed::refresh), and the settings file (Config). The SD card is a folder under /tmp (sd.h); the network and
// the workers are faked.

#include "app/config.hpp"
#include "domain/installed.hpp"
#include "domain/installs.hpp"
#include "services/updates.hpp"
#include "services/item_updates.hpp"
#include "services/local.hpp"
#include "sys/files.hpp"
#include "sys/jobs.hpp"
#include "sys/log.hpp"
#include "sys/net.hpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace tz;

namespace
{

const std::string kDir = "/tmp/themezer-files-test";
std::vector<library::Entry> scanEntries;
std::string disposition;
std::string failRename; // a rename to this path fails, as a power cut or a full card would make it

} // namespace

// the SD card (sd.h)
const char* testSd(const char* path)
{
    static thread_local std::string mapped;
    if (!path || (std::strncmp(path, "/Themes", 7) != 0 && std::strncmp(path, "/switch", 7) != 0 &&
                  std::strncmp(path, "/atmosphere", 11) != 0 && std::strncmp(path, "/bootloader", 11) != 0))
        return path;
    mapped = kDir + path;
    return mapped.c_str();
}

int testRename(const char* from, const char* to)
{
    if (to == failRename)
        return -1;
    const std::string a = testSd(from), b = testSd(to);
    return (rename)(a.c_str(), b.c_str());
}

namespace tz
{
namespace log
{
void info(const char*, ...) {}
void warn(const char*, ...) {}
void error(const char*, ...) {}
} // namespace log
namespace jobs
{
void run(Lane, std::function<void()>) {}
void post(std::function<void()>) {}
const CancelToken& leaving()
{
    static const CancelToken token;
    return token;
}
} // namespace jobs
namespace net
{
Response get(const std::string&, const CancelToken*, Progress*, long, const char*)
{
    return {};
}
Response post(const std::string&, const std::string&, const char*, const CancelToken*, long)
{
    assert(false);
    return {};
}
bool Response::tls() const { return false; }
bool Response::cancelled() const { return false; }
Response download(const std::string&, FILE* file, const CancelToken*, Progress*)
{
    Response response;
    response.status = 200;
    response.contentDisposition = disposition;
    assert(std::fputs("theme with layout", file) >= 0);
    return response;
}
} // namespace net
namespace local
{
Library& Library::get()
{
    static Library library;
    return library;
}
void Library::rescan(std::function<void()> then)
{
    entries_ = scanEntries;
    if (then)
        then();
}
} // namespace local
namespace library
{
std::optional<int64_t> builtAt(const std::string&) { return std::nullopt; }
// the file's contents stand for its fingerprint: empty when it isn't there
std::string fingerprint(const std::string& path);
} // namespace library
} // namespace tz

namespace
{

bool exists(const std::string& path)
{
    return access(path.c_str(), F_OK) == 0;
}

void put(const std::string& path, const std::string& text)
{
    FILE* file = fopen(path.c_str(), "wb");
    assert(file);
    std::fwrite(text.data(), 1, text.size(), file);
    std::fclose(file);
}

std::string get(const std::string& path)
{
    FILE* file = fopen(path.c_str(), "rb");
    if (!file)
        return "";
    std::string text;
    char block[256];
    while (const size_t got = std::fread(block, 1, sizeof(block), file))
        text.append(block, got);
    std::fclose(file);
    return text;
}

void fresh()
{
    const int status = std::system(("rm -rf " + kDir + " && mkdir -p " + kDir + "/Themes/ThemezerNX " + kDir +
                                    "/switch/.themezer-nx " + kDir +
                                    "/atmosphere/contents/0100000000001000/romfs/lyt " + kDir + "/bootloader")
                                       .c_str());
    assert(status == 0);
    failRename.clear();
    for (int slot = 0; slot < installs::kSlotCount; ++slot)
        installs::unqueue(slot);
}

void testReplace()
{
    const std::string path = "/Themes/ThemezerNX/settings.json", old = path + ".old", staged = path + ".part";

    // first time: nothing to put aside
    fresh();
    put(staged, "one");
    assert(updates::replace(staged, path));
    assert(get(path) == "one" && !exists(old) && !exists(staged));

    // over the one there: no .old left
    put(staged, "two");
    assert(updates::replace(staged, path));
    assert(get(path) == "two" && !exists(old) && !exists(staged));

    // the new one can't go in: the old one comes back
    put(staged, "three");
    failRename = path;
    assert(!updates::replace(staged, path));
    failRename.clear();
    // (the failed rename back was failRename's too, so the old one waits in .old; the next replace brings it back)
    assert(!exists(staged) && get(old) == "two");

    // a power cut between the renames left only the .old: recover brings it back, before a loader reads it
    fresh();
    put(old, "saved");
    updates::recover(path);
    assert(get(path) == "saved" && !exists(old));

    // with both there, the cut came after the new one was in: nothing changes
    put(old, "older");
    updates::recover(path);
    assert(get(path) == "saved" && get(old) == "older");

    // only the .old, and it can't be renamed back: replace never unlinks it while path is missing
    fresh();
    put(old, "last copy");
    put(staged, "new");
    failRename = path;
    assert(!updates::replace(staged, path));
    failRename.clear();
    assert(get(old) == "last copy" && !exists(path));

    // only the .old, and the new one goes in: the new one, from the .old's place
    fresh();
    put(old, "last copy");
    put(staged, "new");
    assert(updates::replace(staged, path));
    assert(get(path) == "new" && !exists(old));
    std::puts("replace: in place, over one, failing, and after a cut passed");
}

void testWrite()
{
    fresh();
    const std::string path = "/Themes/ThemezerNX/installed.json";
    const std::string text = "{\"a\":1}";
    assert(files::write(path, {reinterpret_cast<const uint8_t*>(text.data()), text.size()}));
    assert(get(path) == text && !exists(path + ".part") && !exists(path + ".old"));
    const std::string longer = "{\"a\":1,\"b\":2}";
    assert(files::write(path, {reinterpret_cast<const uint8_t*>(longer.data()), longer.size()}));
    assert(get(path) == longer && !exists(path + ".part"));

    // a folder that isn't there: an error, and nothing left behind
    const auto missing = files::write("/Themes/nowhere/x.json", {reinterpret_cast<const uint8_t*>(text.data()), 1});
    assert(!missing && missing.error().kind == themezer::ErrorKind::Storage);
    assert(!exists("/Themes/nowhere/x.json.part"));
    std::puts("files::write: new, over one, and a missing folder passed");
}

void testRemoveFolder()
{
    fresh();
    const std::string pack = "/Themes/ThemezerNX/Glass by someone (Themezer-20388)";
    mkdir(pack.c_str(), 0755);
    assert(files::removeFolder(pack) && !exists(pack));

    // something else in it: the folder stays, and that isn't an error
    mkdir(pack.c_str(), 0755);
    put(pack + "/notes.txt", "stray file");
    assert(files::removeFolder(pack) && get(pack + "/notes.txt") == "stray file");

    // one that can't go and has nothing in it is an error, with errno in its detail
    const auto missing = files::removeFolder("/Themes/ThemezerNX/not there");
    assert(!missing && missing.error().kind == themezer::ErrorKind::Storage);
    assert(missing.error().detail.find("(remove: errno ") != std::string::npos);
    std::puts("files::removeFolder: empty, with a stray file, and missing passed");
}

themezer::Item item(const std::string& id, const std::string& name, int target)
{
    themezer::Item made;
    made.id = id;
    made.name = name;
    made.creator = "someone";
    made.target = target;
    return made;
}

void testDownloads()
{
    fresh();
    const std::string root = "/Themes/ThemezerNX";
    const auto save = [](const themezer::Item& theme, const std::string& folder) {
        auto result = themezer::downloadInto("fixture", folder, theme.fileName(), CancelToken{}, nullptr);
        assert(result && result->size() <= 240);
        const auto part = result->size() <= 235 ? *result + ".part" : result->substr(0, result->rfind('.')) + ".part";
        assert(part.size() <= 240 && get(*result) == "theme with layout" && !exists(part));
        return *result;
    };
    // Two long Content-Disposition names and the locally generated .part that failed to open.
    const auto check = [&](size_t bytes, const std::string& pack, const std::string& name, const std::string& author,
                           const std::string& id, int target, const std::string& part, const std::string& layout) {
        const std::string folder = root + "/" + pack;
        const std::string prefix = name + " by " + author + " (" + part;
        const std::string suffix = ") (Themezer-" + id + ").nxtheme";
        const std::string old = prefix + ", " + layout + suffix;
        assert(folder.size() + 1 + old.size() + (bytes == 273 ? 5 : 0) == bytes);
        auto theme = item(id, name, target);
        theme.creator = author;
        theme.layout = bytes == 273 ? layout : "";
        disposition = bytes == 273 ? "" : "attachment; filename=\"" + old + "\"";
        assert(save(theme, folder) == folder + "/" + prefix + suffix);
    };
    check(262, "(22.5.0) OEM Banned Vertical + No Badges by CarpetBanana (Themezer-196A0)",
          "(22.5.0) OEM Banned Vertical + No Badges (Home Menu)", "CarpetBanana", "15D30", 0, "Home Menu",
          "OEM Banned Vertical Home Menu - No Name Badges by CarpetBanana");
    check(273, "DBZ & NARUTO EDITION V2 by chillvibezlegend-chillvibezlegend (Themezer-269B7)",
          "News - Tomoyo Kurosawa Stage Play 2022News", "chillvibezlegend-chillvibezlegend", "269BD", 6,
          "News", "50% Scale Everything to the left and no header by Glowmoss");
    check(278, "Tears of The Kingdom Animated Landscape Vertical by gmendezm (Themezer-18A96)",
          "Sehnsucht TOKT Landscape Vertical", "gmendezm", "103A1", 0, "Home Menu",
          "Sehnsucht TOKT Landscape Vertical by Migush, usiruktv, Healdeal, Kalyvara, M1ke, El Gato Fiestero");

    auto shortTheme = item("BA", "Night by Day (v2, blue)", 1);
    shortTheme.layout = "Short by Artist";
    disposition = "attachment; filename*=UTF-8''Wrong%20(Themezer-FF).nxtheme";
    assert(save(shortTheme, root) == root + "/Night by Day (v2, blue) by someone (Lockscreen) (Themezer-BA).nxtheme");
    shortTheme.layout.clear();
    shortTheme.id = "BB";
    disposition.clear();
    assert(save(shortTheme, root) == root + "/Night by Day (v2, blue) by someone (Lockscreen) (Themezer-BB).nxtheme");

    // Remote IDs aren't published. Two names folded or shortened to the same spelling keep separate files.
    auto remote = item("R123", "Café", 0);
    remote.remote = true;
    const auto first = save(remote, root);
    put(first, "mine");
    remote.name = "Cafe";
    remote.id = "R456";
    const auto next = save(remote, root);
    assert(next.ends_with("(Themezer Remote Install) (2).nxtheme") && get(first) == "mine");
    names::Parts parsed;
    assert(names::parseFile(next.substr(root.size() + 1), parsed) && parsed.target == 0 && parsed.id.empty());
    remote.kind = themezer::Kind::Splashes;
    remote.name.assign(300, 'x');
    const auto splash = save(remote, root + "/Splashes");
    remote.name += "other";
    const auto second = save(remote, root + "/Splashes");
    assert(splash.size() == 239 && second.size() == 239 && second.ends_with(" (2).bmp"));

    // An interrupted download and backup are never overwritten.
    const auto file = shortTheme.fileName();
    put(file.path(root, 2) + ".part", "part");
    put(file.path(root, 3) + ".old", "old");
    assert(save(shortTheme, root) == file.path(root, 4));
    assert(get(file.path(root, 2) + ".part") == "part" && get(file.path(root, 3) + ".old") == "old");

    // The final pack has much less space than the staging folder. Replace only a known old copy.
    auto update = item("1E93D", std::string(250, 'a'), 0);
    const auto change = update.fileName();
    const std::string pack = names::packPath("", std::string(95, 'p'), "artist", "ABC", {change});
    assert(mkdir(pack.c_str(), 0755) == 0);
    const auto legacy = pack + "/Old by me (Home Menu, JAG by Artist) (Themezer-T1E93D).nxtheme";
    put(legacy, "previous");
    put(change.path(pack), "unrelated");
    std::vector<std::string> replaced;
    auto apply = [&](const std::string& old) {
        const auto stage = save(update, installs::temporaryFolder());
        assert(stage.size() == 240);
        auto placed = themezer::placeUpdate(stage, pack, change, {old}, replaced);
        assert(!exists(stage));
        return placed;
    };
    failRename = change.path(pack, 2);
    assert(!apply(legacy) && replaced.empty() && get(legacy) == "previous");
    failRename.clear();
    auto placed = apply(legacy);
    assert(placed && *placed == change.path(pack, 2) && placed->size() == 235);
    assert(!exists(legacy) && replaced == std::vector<std::string>{legacy});
    assert(get(change.path(pack)) == "unrelated" && get(*placed) == "theme with layout");
    put(*placed, "previous");
    assert(apply(*placed).value() == *placed && get(*placed) == "theme with layout" && !exists(*placed + ".old"));
    std::puts("downloads: layout-free names, path limits, collisions and staged updates passed");
}

void testRemoteUpdates()
{
    const std::string root = "/Themes/ThemezerNX";
    for (bool splash : {false, true})
    {
        fresh();
        scanEntries.clear();
        auto catalogue = item("AC", "New", splash ? -1 : 4);
        catalogue.kind = splash ? themezer::Kind::Splashes : themezer::Kind::Themes;
        catalogue.downloadUrl = "fixture";
        auto remote = catalogue;
        remote.remote = true;
        remote.id = "R12345";
        remote.name = "My theme (Themezer-AC)";
        const auto first = remote.fileName().path(root);
        const auto second = remote.fileName().path(root, 2);
        const auto original = catalogue.fileName().path(root);
        put(first, "remote");
        put(second, "copy");
        put(original, "old");
        for (const auto& path : {first, second, original})
        {
            library::Entry entry;
            entry.kind = splash ? library::Kind::Splash : library::Kind::Theme;
            entry.path = path;
            entry.fileName = path.substr(root.size() + 1);
            names::Parts parts;
            assert(names::parseFile(entry.fileName, parts));
            entry.themezerId = parts.id;
            scanEntries.push_back(entry);
            assert(names::remoteInstall(entry.fileName) == (path != original));
            assert(names::idInFileName(entry.fileName).has_value() == (path == original));
            assert(parts.target == catalogue.target);
            assert(parts.id == (path == original ? "AC" : ""));
            assert(parts.name == (path == original ? catalogue.name : remote.name));
        }
        local::Library::get().rescan();
        const auto plans = itemupdates::plan({catalogue});
        assert(plans.size() == 1 && plans.front().steps.size() == 1);
        const auto& step = plans.front().steps.front();
        assert(step.others == std::vector<std::string>{original});
        const std::string stage = "/switch/.themezer-nx/stage";
        put(stage, "new");
        std::vector<std::string> replaced;
        auto placed = themezer::placeUpdate(stage, root, step.file, step.others, replaced);
        assert(placed && *placed == original && get(original) == "new");
        assert(get(first) == "remote" && get(second) == "copy");
    }
    std::puts("remote installs: catalogue updates spared both copies of the theme and splash");
}

void testInstaller()
{
    fresh();
    assert(installs::installerTakes("/Themes/Home Menu/Dark by someone.nxtheme"));
    assert(!installs::installerTakes("/Themes/Dark, Blue.nxtheme"));
    assert(!installs::installerTakes("/Themes/Dark(_)Blue.nxtheme"));
    assert(!installs::installerTakes("/Themes/Café.nxtheme"));

    // a plain path goes as it is, its spaces as "(_)"; one it can't take, as a copy in /switch/.themezer-nx
    const std::string plain = "/Themes/Dark by someone.nxtheme", comma = "/Themes/Dark, Blue.nxtheme";
    installs::queue(0, plain, item("T1", "Dark", 0));
    installs::queue(4, comma, item("T2", "Blue", 4));
    assert(installs::pathForInstaller(0) == plain);
    assert(installs::pathForInstaller(4) == "/switch/.themezer-nx/install-4.nxtheme");
    assert(installs::installerArgs("/switch/NXThemesInstaller.nro") ==
           "/switch/NXThemesInstaller.nro installtheme=/Themes/Dark(_)by(_)someone.nxtheme,"
           "/switch/.themezer-nx/install-4.nxtheme");

    // the copies: made for the one it can't take, and a missing file keeps the queue and says so
    put(comma, "theme");
    assert(installs::copyForInstaller());
    assert(get("/switch/.themezer-nx/install-4.nxtheme") == "theme");
    assert(!exists("/switch/.themezer-nx/install-0.nxtheme"));
    installs::queue(7, "/Themes/Splash, gone.bmp", item("S1", "Gone", -1));
    const auto copied = installs::copyForInstaller();
    assert(!copied && copied.error().kind == themezer::ErrorKind::Storage && installs::queuedCount() == 3);
    // with no extension, none on the copy either
    installs::queue(7, "/Themes/Splash, odd", item("S1", "Odd", -1));
    assert(installs::pathForInstaller(7) == "/switch/.themezer-nx/install-7");

    // the loader's limit: each space takes two more characters, which exitApp and the hand-off count
    fresh();
    const std::string head = "/switch/NXThemesInstaller.nro installtheme=";
    std::string name = "/Themes/";
    name += std::string(installs::kMaxArgs - head.size() - name.size() - 10 - 2 * 3, 'a');
    name += "   .nxtheme"; // three spaces, each "(_)"
    installs::queue(0, name, item("T1", "Long", 0));
    assert(installs::installerArgs("/switch/NXThemesInstaller.nro").size() == installs::kMaxArgs + 1);
    name.erase(8, 1);
    installs::queue(0, name, item("T1", "Long", 0));
    assert(installs::installerArgs("/switch/NXThemesInstaller.nro").size() == installs::kMaxArgs);
    std::puts("installs: what the installer takes, its arguments, the copies and the length passed");
}

void testRecord()
{
    const std::string home = "/atmosphere/contents/0100000000001000/romfs/lyt/ResidentMenu.szs";

    // queued on the way out, the installer changes the file: the queued theme is the record
    fresh();
    put(home, "nintendo's");
    installs::queue(0, "/Themes/Dark.nxtheme", item("T1", "Dark", 0));
    installed::noteQueued();
    installs::unqueue(0);
    put(home, "dark");
    installed::refresh();
    assert(installed::part(0).name == "Dark" && installed::part(0).themezerId == "T1");
    assert(installed::part(0).custom && installed::part(0).fingerprint == "dark");
    installed::refresh(); // again: kept
    assert(installed::part(0).name == "Dark");

    // a power cut left only installed.json's .old: the record comes back
    assert((std::rename)((kDir + "/Themes/ThemezerNX/installed.json").c_str(),
                       (kDir + "/Themes/ThemezerNX/installed.json.old").c_str()) == 0);
    installed::refresh();
    assert(installed::part(0).name == "Dark" && exists("/Themes/ThemezerNX/installed.json"));

    // installed with something else: dropped, still custom
    put(home, "someone else's");
    installed::refresh();
    assert(installed::part(0).name.empty() && installed::part(0).custom);

    // queued, but the installer didn't change the file (it failed, or the player left it): no record
    installs::queue(0, "/Themes/Blue.nxtheme", item("T2", "Blue", 0));
    installed::noteQueued();
    installs::unqueue(0);
    installed::refresh();
    assert(installed::part(0).name.empty());

    // its file gone: not custom, no record
    put(home, "blue");
    installs::queue(0, "/Themes/Blue.nxtheme", item("T2", "Blue", 0));
    installed::noteQueued();
    installs::unqueue(0);
    put(home, "blue 2");
    installed::refresh();
    assert(installed::part(0).name == "Blue");
    unlink(home.c_str());
    installed::refresh();
    assert(installed::part(0).name.empty() && !installed::part(0).custom);
    std::puts("installed: pending, record, kept, recovered and dropped passed");
}

// settings.json: an old one without a language follows the console; a language, even one this version doesn't know,
// is kept through a save; System is saved as no language
void testConfig()
{
    fresh();
    const std::string path = "/Themes/ThemezerNX/settings.json";
    put(path, R"({"music": false, "sfx": true, "updateCheck": true, "migrations": {"v3-names": true}})");
    Config old;
    old.load();
    assert(!old.music && old.language.empty() && old.migrations.contains("v3-names") && old.appUpdateCheck);

    old.language = "zh-Hans";
    old.appUpdateCheck = false;
    old.save();
    Config chosen;
    chosen.load();
    assert(chosen.language == "zh-Hans" && !chosen.music && chosen.migrations.contains("v3-names"));
    assert(!chosen.appUpdateCheck && chosen.updateCheck);

    put(path, R"({"language": "xx-Future"})");
    Config unknown;
    unknown.load();
    assert(unknown.language == "xx-Future");
    unknown.save();
    assert(get(path).find("\"language\":\"xx-Future\"") != std::string::npos);

    put(path, R"({"language": 7})");
    Config wrong;
    wrong.load();
    assert(wrong.language.empty());
    wrong.save();
    assert(get(path).find("language") == std::string::npos);
    std::puts("settings: an old file, the app update check, a language, an unknown one kept, and a wrong one dropped passed");
}

// music-off: the music is off on a new SD card and stays as chosen after a save; an older version's settings have it
// turned off once (saved at once, before anything plays), and turned on again after that it stays on
void testMusicOff()
{
    const std::string path = "/Themes/ThemezerNX/settings.json";

    // a new SD card: off, and turned on and saved it stays on
    fresh();
    Config first;
    first.load();
    assert(!first.music && first.sfx && first.migrations.contains("music-off"));
    assert(!exists(path)); // nothing to save yet
    first.music = true;
    first.save();
    Config next;
    next.load();
    assert(next.music && next.migrations.contains("music-off"));

    // an older version's settings with the music on: off once, saved, the other migrations and settings kept
    fresh();
    put(path, R"({"music": true, "sfx": false, "updateCheck": false, "language": "de", "migrations": {"v3-names": true}})");
    Config older;
    older.load();
    assert(!older.music && !older.sfx && !older.updateCheck && older.language == "de");
    assert(older.migrations.contains("music-off") && older.migrations.contains("v3-names"));
    Config saved;
    saved.load();
    assert(!saved.music && !saved.sfx && saved.language == "de" && saved.migrations.contains("music-off") &&
           saved.migrations.contains("v3-names"));
    assert(get(path).find("\"music-off\":true") != std::string::npos);

    // turned on again after that: stays on
    saved.music = true;
    saved.save();
    Config again;
    again.load();
    assert(again.music);
    put(path, R"({"music": true, "migrations": {"music-off": true}})");
    Config done;
    done.load();
    assert(done.music);

    // an older version's settings with the music off: stays off, the ID recorded
    put(path, R"({"music": false, "migrations": {"v3-names": true}})");
    Config off;
    off.load();
    assert(!off.music && off.migrations.contains("music-off"));
    assert(get(path).find("\"music-off\":true") != std::string::npos);

    // unreadable settings: off, the file left as it is until a save, no other migration marked done
    put(path, "{\"music\": tr");
    Config broken;
    broken.load();
    assert(!broken.music && broken.migrations.contains("music-off") && !broken.migrations.contains("v3-names"));
    assert(get(path) == "{\"music\": tr");
    std::puts("settings: music off on a new SD card, turned off once for an older one, and kept when turned on passed");
}

} // namespace

std::string tz::library::fingerprint(const std::string& path)
{
    return get(path);
}

int main()
{
    testReplace();
    testWrite();
    testRemoveFolder();
    testDownloads();
    testRemoteUpdates();
    testInstaller();
    testRecord();
    testConfig();
    testMusicOff();
    std::system(("rm -rf " + kDir).c_str());
    return 0;
}
