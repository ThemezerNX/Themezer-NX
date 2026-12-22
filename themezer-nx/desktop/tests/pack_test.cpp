// The ordinary pack save worker with a disposable SD root and a real scan. No network or renderer.
#include "domain/installs.hpp"
#include "services/local.hpp"
#include "services/item_updates.hpp"
#include "services/updates.hpp"
#include "sys/log.hpp"
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace tz;
using themezer::Item;
using themezer::Kind;
static std::string root;
static std::string fail, failRename;
static std::string newerName = "M";
static std::vector<std::string> calls, parts;

const char* testSd(const char* path)
{
    static thread_local std::string mapped;
    assert(path && path[0] == '/' && !root.empty());
    assert(std::strlen(path) <= names::kMaxPath);
    mapped = root + path;
    return mapped.c_str();
}
int testRename(const char* from, const char* to)
{
    parts.emplace_back(from);
    if (failRename == to)
    {
        failRename.clear(); // fail once so the rollback itself can run
        errno = EIO;
        return -1;
    }
    const std::string a = testSd(from), b = testSd(to);
    return (rename)(a.c_str(), b.c_str());
}
namespace tz::jobs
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
    static CancelToken t;
    return t;
}
} // namespace tz::jobs
namespace tz::log
{
void info(const char*, ...)
{
}
void warn(const char*, ...)
{
}
void error(const char*, ...)
{
}
size_t largestBlock()
{
    return 0;
}
} // namespace tz::log
namespace tz::net
{
Response get(const std::string&, const CancelToken*, Progress*, long, const char*)
{
    abort();
}
Response post(const std::string&, const std::string& body, const char*, const CancelToken*, long)
{
    // Use the real GraphQL client. The pack comes first and the scan can return its themes in either order.
    assert(body.contains("CheckUpdates") && body.contains("P2132E") && body.contains("T21330") &&
           body.contains("T2132F") && body.contains("a2:checkUpdatesById") && !body.contains("a3:checkUpdatesById"));
    const std::string newer = R"([{"__typename":"SwitchTheme","hexId":"21330","name":")" + newerName +
                              R"(","creator":{"username":"A"},"target":"Psl","downloadUrl":"updated"}])";
    const bool first = body.find("T21330") < body.find("T2132F");
    const std::string json = R"({"data":{"switch":{"a0":[],"a1":)" + (first ? newer : "[]") +
                             R"(,"a2":)" + (first ? "[]" : newer) + "}}}";
    Response response;
    response.status = 200;
    response.body.assign(json.begin(), json.end());
    return response;
}
bool Response::tls() const
{
    return false;
}
bool Response::cancelled() const
{
    return false;
}
Response download(const std::string& url, FILE* f, const CancelToken*, Progress*)
{
    calls.push_back(url);
    Response r;
    r.status = url == fail ? 500 : 200;
    fputs(url.c_str(), f);
    return r;
}
} // namespace tz::net
static void put(const std::string& path, const char* content)
{
    FILE* f = fopen(path.c_str(), "wb");
    assert(f && fputs(content, f) >= 0 && !fclose(f));
}
static std::string readFile(const std::string& path)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return {};
    char buf[64]{};
    fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    return buf;
}
static Item member(std::string id, std::string name, int target)
{
    Item t;
    t.kind = Kind::Themes;
    t.id = id;
    t.name = name;
    t.creator = "A";
    t.target = target;
    t.packId = "2132E";
    t.downloadUrl = id;
    return t;
}
static Item pairPack()
{
    Item pack;
    pack.kind = Kind::Packs;
    pack.id = "2132E";
    pack.name = "Mixed";
    pack.creator = "A";
    pack.themes = {member("2132F", "N", 0), member("21330", "M", 4)};
    return pack;
}
static std::string fixture(size_t length)
{
    char pattern[] = "/tmp/themezer-pack-XXXXXX";
    if (!root.empty())
        std::filesystem::remove_all(root);
    if (!mkdtemp(pattern))
        std::abort();
    root = pattern;
    calls.clear();
    parts.clear();
    fail.clear();
    failRename.clear();
    const std::string prefix = "/Themes/ThemezerNX/", tag = " (Themezer-2132E)";
    const std::string dir = prefix + std::string(length - prefix.size() - tag.size(), 'p') + tag;
    assert(mkdir("/Themes", 0755) == 0 && mkdir("/Themes/ThemezerNX", 0755) == 0 && mkdir(dir.c_str(), 0755) == 0);
    put(dir + "/notes.txt", "keep");
    return dir;
}

static local::PackDownload::Result save(const Item& pack)
{
    auto& library = local::Library::get();
    library.rescan();
    std::vector<int> chosen;
    for (size_t i = 0; i < pack.themes.size(); ++i)
        chosen.push_back(static_cast<int>(i));
    local::PackDownload task(pack, std::move(chosen), true);
    net::Progress progress;
    auto result = task.run(CancelToken{}, progress, [](int, const std::string&) {});
    library.rescan();
    return result;
}

static void checkPack(const Item& pack, const std::string& dir, size_t count, bool complete)
{
    const auto& library = local::Library::get();
    assert(library.packs().size() == 1 && library.packs()[0].dir == dir);
    assert(library.packs()[0].themes.size() == count && library.has(pack) == complete);
    assert(readFile(dir + "/notes.txt") == "keep");
}

static std::expected<std::string, themezer::Error> updateMember(const std::string& expectedCopy = {})
{
    auto& library = local::Library::get();
    bool checked = false;
    itemupdates::check([&](const std::expected<size_t, themezer::Error>& count) {
        assert(count && *count == 1);
        checked = true;
    });
    const auto* newer = itemupdates::find(Kind::Themes, "21330");
    assert(checked && newer && !itemupdates::find(Kind::Packs, "2132E") && !itemupdates::find(Kind::Themes, "2132F"));
    const auto plans = itemupdates::plan({*newer});
    assert(plans.size() == 1 && plans[0].steps.size() == 1);
    const auto& step = plans[0].steps.front();
    assert(step.others.size() == 1);
    assert(expectedCopy.empty() || step.others.front() == expectedCopy);
    const auto stage = themezer::downloadInto(step.url, installs::temporaryFolder(), step.file, CancelToken{}, nullptr);
    assert(stage && readFile(*stage) == "updated");
    const auto& old = step.others.front();
    const auto folder = step.folder.empty() ? old.substr(0, old.rfind('/')) : step.folder;
    std::vector<std::string> replaced;
    auto placed = themezer::placeUpdate(*stage, folder, step.file, step.others, replaced);
    assert(access(stage->c_str(), F_OK) != 0);
    if (placed)
        itemupdates::forget({step.key});
    else
        assert(replaced.empty());
    library.rescan();
    return placed;
}

static bool individualUpdates()
{
    bool ok = true;
    const auto pack = pairPack();
    for (size_t size : {184, 187, 188, 189, 190, 191, 192})
    {
        const auto dir = fixture(size);
        const auto& home = pack.themes[0];
        auto first = themezer::downloadInto(home.downloadUrl, dir, home.fileName(), CancelToken{}, nullptr);
        assert(first && readFile(*first) == "2132F");
        const auto saved = save(pack);
        assert(!saved.failed && saved.done.size() == 2);
        checkPack(pack, dir, 2, true);
        const auto& n = saved.done[0].second;
        const auto& m = saved.done[1].second;
        const auto backup = m.size() + 4 <= names::kMaxPath ? m + ".old" : m.substr(0, m.rfind('.')) + ".old";
        if (size == 188 || size == 190 || size == 192)
        {
            // Neither an interrupted replacement nor a failed swap should cost us a member.
            put(backup, "other");
            const auto collision = updateMember();
            assert(!collision && collision.error().kind == themezer::ErrorKind::Storage);
            assert(readFile(backup) == "other" && readFile(n) == "2132F" && readFile(m) == "21330");
            assert(itemupdates::find(Kind::Themes, "21330"));
            checkPack(pack, dir, 2, true);
            assert(unlink(backup.c_str()) == 0);

            failRename = backup;
            const auto aside = updateMember();
            assert(!aside && aside.error().kind == themezer::ErrorKind::Storage && failRename.empty());
            assert(readFile(n) == "2132F" && readFile(m) == "21330" && access(backup.c_str(), F_OK) != 0);
            checkPack(pack, dir, 2, true);

            failRename = m;
            const auto failed = updateMember();
            assert(!failed && failed.error().kind == themezer::ErrorKind::Storage && failRename.empty());
            assert(readFile(n) == "2132F" && readFile(m) == "21330" && access(backup.c_str(), F_OK) != 0);
            assert(parts.back() == backup && itemupdates::find(Kind::Themes, "21330"));
            checkPack(pack, dir, 2, true);
        }
        const auto placed = updateMember();
        assert(access(backup.c_str(), F_OK) != 0 && !itemupdates::find(Kind::Themes, "21330"));
        const auto& library = local::Library::get();
        const bool kept = placed && *placed == m && readFile(n) == "2132F" && readFile(m) == "updated";
        std::printf("individual update: folder %zu, kept both paths %d, packs %zu, complete %d\n",
                    size, kept, library.packs().size(), library.has(pack));
        if (!kept || !library.has(pack) || library.packs().size() != 1)
            ok = false;
    }
    return ok;
}

// Earlier collisions can disappear between a pack download and the next update.
static bool numberedUpdate(size_t size, unsigned copy, bool keepStale)
{
    const auto pack = pairPack();
    const auto dir = fixture(size);
    const auto home = dir + "/N by A (Home Menu) (Themezer-2132F).nxtheme";
    put(home, "original N");
    const auto stem = [&](unsigned i) {
        return dir + "/M by A (Player Select) (Themezer-21330)" + (i == 1 ? "" : " (" + std::to_string(i) + ")");
    };
    std::vector<std::string> stale;
    for (unsigned i = 1; i < copy; ++i)
    {
        const auto base = stem(i);
        const auto part = base + ".nxtheme.part";
        stale.push_back(part.size() <= 240 ? part : base + ".part");
        put(stale.back(), "interrupted");
    }
    const auto saved = save(pack);
    const auto path = stem(copy) + ".nxtheme";
    if (path.size() > 240)
    {
        assert(saved.failed == 1 && saved.firstError.kind == themezer::ErrorKind::Storage);
        assert(calls.empty() && readFile(home) == "original N");
        for (const auto& part : stale)
            assert(readFile(part) == "interrupted");
        checkPack(pack, dir, 1, false);
        return true;
    }
    assert(!saved.failed && saved.done.size() == 2 && saved.done.back().second == path);
    assert(readFile(path) == "21330" && calls == std::vector<std::string>{"21330"});
    checkPack(pack, dir, 2, true);
    for (const auto& part : stale)
    {
        assert(readFile(part) == "interrupted");
        if (!keepStale)
            assert(unlink(part.c_str()) == 0);
    }

    const auto backup = stem(copy) + ".old";
    if (size == 188 && copy == 2)
    {
        assert(path.size() == 240 && backup.size() == 236);
        // A collision on the known copy must block replacement, even when
        // the unnumbered name is now free. Retry after removing the obstacle.
        for (const auto& occupied : {backup, stem(copy) + ".part"})
        {
            put(occupied, "other");
            const auto blocked = updateMember(path);
            assert(!blocked && blocked.error().kind == themezer::ErrorKind::Storage);
            assert(blocked.error().detail.starts_with(occupied));
            assert(readFile(occupied) == "other" && readFile(path) == "21330");
            assert(itemupdates::find(Kind::Themes, "21330"));
            checkPack(pack, dir, 2, true);
            assert(unlink(occupied.c_str()) == 0);
        }
        failRename = path;
        const auto failed = updateMember(path);
        assert(!failed && failRename.empty() && parts.back() == backup);
        assert(readFile(path) == "21330" && access(backup.c_str(), F_OK) != 0);
        checkPack(pack, dir, 2, true);
    }
    const auto placed = updateMember(path);
    std::printf("numbered update: folder %zu copy %u stale %d: %s\n", size, copy, keepStale,
                !placed ? placed.error().detail.c_str() : *placed == path ? "in place" : "moved");
    if (!placed || *placed != path)
        return false;
    assert(readFile(home) == "original N" && readFile(path) == "updated");
    assert(access(backup.c_str(), F_OK) != 0 && access((stem(1) + ".nxtheme").c_str(), F_OK) != 0);
    assert(!itemupdates::find(Kind::Themes, "21330"));
    for (const auto& part : stale)
        assert(keepStale ? readFile(part) == "interrupted" : access(part.c_str(), F_OK) != 0);
    checkPack(pack, dir, 2, true);
    return true;
}

static void updateTitles()
{
    auto pack = pairPack();
    newerName = "Mario";
    pack.themes[1].name = newerName;
    for (size_t size : {187, 188, 189})
    {
        const auto dir = fixture(size);
        const auto& home = pack.themes[0];
        auto first = themezer::downloadInto(home.downloadUrl, dir, home.fileName(), CancelToken{}, nullptr);
        assert(first);
        const auto saved = save(pack);
        assert(!saved.failed && saved.done.size() == 2);
        const auto& m = saved.done[1].second;
        assert(m.starts_with(dir + (size == 189 ? "/Mari by A" : "/Mario by A")));
        auto placed = updateMember();
        assert(placed && *placed == m && readFile(m) == "updated" && readFile(*first) == "2132F");
        checkPack(pack, dir, 2, true);
    }
    newerName = "M";

    // A legacy short name can be on the card even when its replacement will never fit.
    const auto dir = fixture(193);
    const auto n = dir + "/N (Themezer-2132F).nxtheme";
    const auto m = dir + "/M (Themezer-21330).nxtheme";
    put(n, "original N");
    put(m, "original M");
    local::Library::get().rescan();
    checkPack(pack, dir, 2, true);
    auto result = updateMember();
    assert(!result && result.error().kind == themezer::ErrorKind::Storage && itemupdates::count() == 1);
    assert(result.error().detail.contains(std::to_string(ENAMETOOLONG)));
    assert(readFile(n) == "original N" && readFile(m) == "original M");
    checkPack(pack, dir, 2, true);
}

static bool freshTitles()
{
    bool ok = true;
    const auto mario = member("21330", "Mario", 4);
    for (size_t size : {179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189})
    {
        const auto dir = fixture(size);
        for (int copy : {1, 2})
        {
            const auto saved = themezer::downloadInto("fixture", dir, mario.fileName(), CancelToken{}, nullptr);
            const auto tail = std::string(" by A (Player Select) (Themezer-21330)") +
                              (copy == 1 ? "" : " (2)") + ".nxtheme";
            if (size + 2 + tail.size() > 240)
            {
                assert(!saved);
                continue;
            }
            const auto expected = dir + "/" + mario.name.substr(0, 240 - size - 1 - tail.size()) + tail;
            const auto part = expected.size() <= 235 ? expected + ".part" : expected.substr(0, expected.rfind('.')) + ".part";
            if (!saved || *saved != expected || parts.back() != part || readFile(expected) != "fixture")
            {
                std::printf("title mismatch: folder %zu, copy %d, expected %s, got %s\n", size, copy,
                            expected.c_str() + size, saved ? saved->c_str() + size : "error");
                ok = false;
            }
        }
    }
    return ok;
}

int main()
{
    bool numberedOk = numberedUpdate(189, 2, true) && numberedUpdate(188, 10, true);
    for (bool keep : {true, false})
    {
        numberedOk &= numberedUpdate(188, 2, keep);
        numberedOk &= numberedUpdate(188, 9, keep);
        numberedOk &= numberedUpdate(187, 2, keep);
        numberedOk &= numberedUpdate(187, 10, keep);
        numberedOk &= numberedUpdate(187, 99, keep);
    }
    const bool updated = individualUpdates();
    const bool titles = freshTitles();
    if (!numberedOk || !updated || !titles)
    {
        std::filesystem::remove_all(root);
        return 1;
    }
    updateTitles();
    std::puts("pack: fresh titles, numbered collisions, rollback, retry and oversized replacement passed");
    auto pack = pairPack();
    const auto n = pack.themes[0].fileName(), m = pack.themes[1].fileName();
    for (size_t size : {175, 184, 190, 192})
    {
        const auto dir = fixture(size);
        const auto old = n.path(dir, 1, true);
        put(old, "original");
        const auto result = save(pack);
        assert(!result.failed && !result.cancelled && result.done.size() == 2);
        assert(result.done.front().second == old && readFile(old) == "original");
        const auto saved = dir + "/M by A (Player Select) (Themezer-21330).nxtheme";
        assert(calls == std::vector<std::string>{"21330"} && result.done.back().second == saved);
        assert(readFile(saved) == "21330" && parts.size() == 1);
        assert(parts[0] == (size < 190 ? saved + ".part" : saved.substr(0, saved.rfind('.')) + ".part"));
        assert(access(parts[0].c_str(), F_OK) != 0);
        checkPack(pack, dir, 2, true);
        std::printf("pack: folder %zu, staged %zu, final %zu, one complete pack\n", size, parts[0].size(),
                    saved.size());
    }

    // Only the real collision needs a copy suffix. Preserve both the sidecar and the earlier theme.
    const auto dir = fixture(184);
    put(n.path(dir), "first");
    put(m.path(dir) + ".part", "interrupted");
    const auto numbered = save(pack);
    assert(!numbered.failed && numbered.done.size() == 2 && numbered.done.back().second.ends_with(" (2).nxtheme"));
    assert(readFile(m.path(dir) + ".part") == "interrupted" && readFile(n.path(dir)) == "first");
    assert(readFile(numbered.done.back().second) == "21330");
    checkPack(pack, dir, 2, true);

    // A failed final rename cleans up only our short staging path.
    const auto renameDir = fixture(190);
    put(n.path(renameDir), "first");
    const auto renameTarget = m.path(renameDir, 1, true);
    failRename = renameTarget;
    const auto blocked = save(pack);
    assert(blocked.failed == 1 && blocked.done.size() == 1 && parts.size() == 1);
    assert(access(parts.front().c_str(), F_OK) != 0 && access(renameTarget.c_str(), F_OK) != 0);
    assert(readFile(n.path(renameDir)) == "first");
    checkPack(pack, renameDir, 1, false);

    // Don't truncate another file if even the first numbered copy cannot fit.
    put(parts.front(), "other");
    calls.clear();
    failRename.clear();
    const auto collision = save(pack);
    assert(collision.failed == 1 && calls.empty() && readFile(parts.front()) == "other");
    checkPack(pack, renameDir, 1, false);

    // Even the final path alone is over budget. Leave the existing pack intact and report failure.
    const auto tooDeep = fixture(193);
    const auto first = tooDeep + "/N (Themezer-2132F).nxtheme";
    put(first, "old");
    const auto failed = save(pack);
    assert(failed.failed == 1 && failed.firstError.kind == themezer::ErrorKind::Storage);
    assert(calls.empty() && readFile(first) == "old");
    checkPack(pack, tooDeep, 1, false);

    // A transfer failure after one new member is recoverable. Retry only the missing file.
    const auto partial = fixture(190);
    put(n.path(partial), "original");
    pack.themes.push_back(member("21331", "P", 6));
    fail = "21331";
    const auto interrupted = save(pack);
    assert(interrupted.failed == 1 && interrupted.done.size() == 2 && calls.size() == 2);
    assert(readFile(n.path(partial)) == "original" && readFile(interrupted.done.back().second) == "21330");
    assert(access((pack.themes.back().fileName().path(partial) + ".part").c_str(), F_OK) != 0);
    checkPack(pack, partial, 2, false);
    fail.clear();
    calls.clear();
    const auto retry = save(pack);
    assert(!retry.failed && calls == std::vector<std::string>{"21331"} && retry.done.size() == 3);
    assert(readFile(n.path(partial)) == "original" && readFile(retry.done.back().second) == "21331");
    checkPack(pack, partial, 3, true);

    // An old split must not show the complete badge just because both IDs are somewhere on the card.
    const auto split = fixture(184);
    const auto other = "/Themes/ThemezerNX/" + names::shortPackFolder(pack.id);
    assert(mkdir(other.c_str(), 0755) == 0);
    put(n.path(split), "one");
    put(m.path(other), "two");
    pack.themes.pop_back();
    auto& library = local::Library::get();
    library.rescan();
    assert(library.packs().size() == 2 && !library.has(pack));
    std::filesystem::remove_all(root);
    std::puts("pack: collisions, rename failure, overlong final, interrupted save, retry and split badge passed");
}
