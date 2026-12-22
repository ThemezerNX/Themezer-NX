// The ordinary pack save worker with a disposable SD root and a real scan. No network or renderer.
#include "domain/installs.hpp"
#include "services/local.hpp"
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
Response post(const std::string&, const std::string&, const char*, const CancelToken*, long)
{
    abort();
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

int main()
{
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
    failRename = m.path(renameDir, 1, true);
    const auto blocked = save(pack);
    assert(blocked.failed == 1 && blocked.done.size() == 1 && parts.size() == 1);
    assert(access(parts.front().c_str(), F_OK) != 0 && access(failRename.c_str(), F_OK) != 0);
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
