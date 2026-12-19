#include "scenes/actions.hpp"

#include "core/strings.hpp"
#include "sys/log.hpp"
#include "app/app.hpp"
#include "app/autopilot.hpp"
#include "services/reporter.hpp"
#include "core/version.hpp"
#include "domain/installed.hpp"
#include "domain/installs.hpp"
#include "domain/names.hpp"
#include "domain/outdated.hpp"
#include "scenes/local_details.hpp"
#include "scenes/local_pack.hpp"
#include "services/item_updates.hpp"
#include "services/local.hpp"
#include "services/updates.hpp"
#include "scenes/details.hpp"
#include "scenes/frame.hpp"
#include "scenes/pack.hpp"
#include "sys/audio.hpp"
#include "sys/session.hpp"
#include "ui/overlays.hpp"

#include <switch.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace tz::scenes
{

using namespace gfx;
using themezer::Item;

namespace
{

ui::SceneStack& scenes()
{
    return App::get().scenes();
}

void showError(const std::string& title, const themezer::Error& error, bool warning = false, bool reportable = true)
{
    if (error.kind == themezer::ErrorKind::Cancelled)
    {
        ui::toast(tr("Cancelled"));
        return;
    }
    // in English: the message is in the player's language
    log::error("shown: %s: %s (%s)", themezer::kindName(error.kind), error.english.c_str(), error.detail.c_str());
    std::vector<ui::DialogButton> buttons{{tr("OK"), nullptr, false, ui::key::kA | ui::key::kB}};
    if (error.kind == themezer::ErrorKind::OutOfMemory)
        log::logMemory();
    if (reportable && themezer::shareable(error.kind))
        buttons.insert(buttons.begin(), {tr("Share error"), [error] { report::share(error); }, false, ui::key::kY});
    scenes().emplace<ui::Dialog>(warning ? Icon::Warning : Icon::Error, warning ? color::kWarning : color::kDanger,
                                 title, error.message, std::move(buttons));
}

bool validateLocal(library::Entry& entry)
{
    if (access(entry.path.c_str(), R_OK) != 0)
    {
        showError(tr("Couldn't read it"), themezer::storageError(entry.path));
        return false;
    }
    try
    {
        if (library::readInfo(entry))
            return true;
    }
    catch (const std::bad_alloc&)
    {
        showError(tr("Couldn't install it"), themezer::trError("There isn't enough memory to read this file.",
                                                               themezer::ErrorKind::OutOfMemory, entry.path));
        return false;
    }
    const bool fromThemezer = names::fromThemezer(entry.fileName.empty() ? entry.path : entry.fileName);
    const themezer::Error error = themezer::trError(
        fromThemezer ? "Its files are damaged or unsupported. Try downloading it again."
                     : "Its files are damaged or unsupported. It isn't from Themezer: get it again from where it came from.",
        themezer::ErrorKind::InvalidData, entry.errorDetail);
    showError(tr("Couldn't install it"), error, false, fromThemezer);
    return false;
}

void queueAndSay(const Item& item, const std::string& path)
{
    const int slot = installs::slotOf(item);
    const installs::Queued* before = installs::queued(slot);
    if (before && before->item == installs::itemKey(item))
    {
        ui::toast(trf("“{}” is queued already", item.name));
        return;
    }
    const std::string replaced = before ? before->name : "";
    installs::queue(slot, path, item);
    ui::toast(replaced.empty() ? trf("“{}” is queued. Exit through + to install it.", item.name)
                               : trf("“{}” is queued instead of “{}”", item.name, replaced),
              ui::ToastKind::Success);
}

// "3 themes queued. Exit through + to install them.", one or more
std::string queuedMessage(size_t count)
{
    return trn("{} theme queued. Exit through + to install it.", "{} themes queued. Exit through + to install them.",
               count);
}

// Where a download is kept: a pack's themes in the pack's folder (the one on the SD card already when its name is
// ASCII, else one named as Themezer-NX names the pack's zip), splashes in Splashes, the rest in /Themes/ThemezerNX.
// Main thread.
std::string folderFor(const Item& item)
{
    const std::string root = "/Themes/ThemezerNX";
    if (item.kind == themezer::Kind::Splashes)
        return root + "/Splashes";
    if (item.packId.empty())
        return root;
    // the console can't make a file in a folder with most other characters in its name (names::safe)
    const local::Pack* pack = local::Library::get().findPackById(item.packId);
    if (pack && names::ascii(pack->dir))
        return pack->dir;
    return root + "/" + names::packFolder(item.packName, item.packCreator, item.packId);
}

// Its name when the download doesn't say, as Themezer would name it.
std::string fileFor(const Item& item)
{
    const std::string id = item.remote ? std::string() : item.id;
    return item.kind == themezer::Kind::Splashes ? names::splashFile(item.name, item.creator, id)
                                                 : names::themeFile(item.name, item.creator, item.target, item.layout, id);
}

// The item's file on the SD card already, wherever it is and whatever it's called (downloaded here, or from the
// website); empty when there's none. Main thread.
std::string onSdCard(const Item& item)
{
    if (item.remote)
        return {};
    const auto kind = item.kind == themezer::Kind::Splashes ? library::Kind::Splash : library::Kind::Theme;
    const library::Entry* entry = local::Library::get().findItem(kind, item.id);
    return entry ? entry->path : std::string();
}

struct PackResult
{
    std::vector<std::pair<int, std::string>> done; // the theme's index and where it went
    int failed = 0;
    bool cancelled = false;
    themezer::Error firstError{{}, {}, themezer::ErrorKind::Server};
};

// Downloads the themes of the pack at these indexes (where they aren't on the SD card yet), one after another.
void runPackDownloads(const Item& pack, std::vector<int> chosen, bool queue, bool save)
{
    auto themes = std::make_shared<std::vector<Item>>(pack.themes);
    // what's there already, and where the rest go: the Library is the main thread's
    std::vector<std::string> there, folders;
    for (int index : chosen)
    {
        const Item& theme = (*themes)[static_cast<size_t>(index)];
        there.push_back(onSdCard(theme));
        folders.push_back(folderFor(theme));
    }
    auto overlay = ui::ProgressOverlay::start<PackResult>(
        {queue ? trf("Installing {}", pack.name) : trf("Downloading {}", pack.name), true,
         accentOf(themezer::Kind::Packs).solid},
        [themes, chosen, save, there, folders](ui::TaskProgress& progress, const CancelToken& token) {
            PackResult result;
            const int total = static_cast<int>(chosen.size());
            for (int i = 0; i < total; ++i)
            {
                const Item& theme = (*themes)[static_cast<size_t>(chosen[static_cast<size_t>(i)])];
                progress.set(i, total);
                progress.download.received = 0;
                progress.download.total = 0;
                progress.setStatus(trf("Theme {} of {}: {}", std::to_string(i + 1), std::to_string(total), theme.name));
                std::string path = there[static_cast<size_t>(i)];
                std::expected<void, themezer::Error> done;
                if (path.empty() && save)
                {
                    auto saved = themezer::downloadInto(theme.downloadUrl, folders[static_cast<size_t>(i)],
                                                        fileFor(theme), token, &progress.download);
                    if (saved)
                        path = *saved;
                    else
                        done = std::unexpected(saved.error());
                }
                else if (path.empty())
                {
                    path = installs::temporaryPath(theme);
                    if (!installs::exists(path))
                        done = themezer::download(theme.downloadUrl, path, token, &progress.download);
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
                result.done.emplace_back(chosen[static_cast<size_t>(i)], path);
            }
            progress.set(total, total);
            return result;
        },
        [themes, queue, total = chosen.size()](PackResult result) {
            local::Library::get().rescan();
            if (queue)
            {
                for (const auto& [index, path] : result.done)
                {
                    const Item& theme = (*themes)[static_cast<size_t>(index)];
                    installs::queue(installs::slotOf(theme), path, theme);
                }
            }
            if (result.cancelled)
            {
                // the forms are by the whole count, the second {}
                ui::toast(result.done.empty() ? std::string(tr("Cancelled"))
                                              : format(trPlural("Cancelled after {} of {} theme",
                                                                "Cancelled after {} of {} themes", total),
                                                       {std::to_string(result.done.size()), std::to_string(total)}),
                          ui::ToastKind::Warning);
                return;
            }
            if (result.failed > 0)
            {
                showError(trn("{} theme didn't download", "{} themes didn't download", result.failed),
                          result.firstError, true);
                return;
            }
            const size_t done = result.done.size();
            ui::toast(queue ? queuedMessage(done)
                            : trn("{} theme saved on the SD card", "{} themes saved on the SD card", done),
                      ui::ToastKind::Success);
        });
    scenes().push(std::move(overlay));
}

struct UpdateResult
{
    std::vector<std::string> keys;                          // of what was put in place, for itemupdates::forget
    std::vector<std::pair<std::string, std::string>> moves; // files and folders that went elsewhere, in the order
    int failed = 0;                                         // items
    bool cancelled = false;
    themezer::Error firstError{{}, {}, themezer::ErrorKind::Server};
};

std::string leafOf(const std::string& path)
{
    return path.substr(path.rfind('/') + 1);
}

// Whether the console has the item installed, not only queued: its file changing leaves that copy as it is. Main
// thread.
bool installedCopy(const Item& item)
{
    if (item.kind == themezer::Kind::Packs)
        return std::any_of(item.themes.begin(), item.themes.end(), installedCopy);
    const int slot = installs::slotOf(item);
    if (slot < 0)
        return false;
    const installed::Part& part = installed::part(slot);
    if (!part.custom)
        return false;
    names::Parts source;
    if (names::parseFile(part.source.substr(part.source.find_last_of('/') + 1), source) && !source.id.empty())
        return itemupdates::same(source.id, item);
    return itemupdates::same(part.themezerId, item);
}

// Puts the plans' files on the SD card one by one: each downloaded to the temporary folder, then swapped in, so a failed
// or cut download leaves the old file. A pack's folder changes (themes Themezer no longer lists move out, it takes
// Themezer's name) only when all its themes got in.
void runUpdates(std::vector<itemupdates::Plan> plans, size_t count, bool installedCopies)
{
    int total = 0;
    for (const itemupdates::Plan& plan : plans)
        total += static_cast<int>(plan.steps.size());
    const std::string name = plans.front().name;
    auto overlay = ui::ProgressOverlay::start<UpdateResult>(
        {count == 1 ? trf("Updating {}", name) : trn("Updating {} item", "Updating {} items", count), true,
         color::kPrimary},
        [plans = std::move(plans), total](ui::TaskProgress& progress, const CancelToken& token) {
            UpdateResult result;
            int at = 0;
            for (const itemupdates::Plan& plan : plans)
            {
                int failedSteps = 0;
                const auto fail = [&](themezer::Error error) {
                    if (result.firstError.message.empty())
                        result.firstError = std::move(error);
                    ++failedSteps;
                };
                for (const itemupdates::Step& step : plan.steps)
                {
                    progress.set(at, total);
                    progress.download.received = 0;
                    progress.download.total = 0;
                    ++at;
                    progress.setStatus(trf("{} of {}: {}", std::to_string(at), std::to_string(total), step.name));
                    auto staged = themezer::downloadInto(step.url, installs::temporaryFolder(), step.fallback, token,
                                                         &progress.download);
                    if (!staged)
                    {
                        if (staged.error().kind == themezer::ErrorKind::Cancelled)
                        {
                            result.cancelled = true;
                            break;
                        }
                        fail(staged.error());
                        continue;
                    }
                    // the items before it may have moved its copies: a theme its pack no longer lists, a renamed pack folder
                    std::vector<std::string> others;
                    for (const std::string& other : step.others)
                        others.push_back(outdated::rebased(other, result.moves));
                    const std::string folder = step.folder.empty()
                                                   ? others.front().substr(0, others.front().rfind('/'))
                                                   : outdated::rebased(step.folder, result.moves);
                    mkdir(folder.c_str(), 0777); // a pack's ASCII-named folder, new (itemupdates::plan)
                    const std::string final = folder + "/" + leafOf(*staged);
                    std::vector<std::string> replaced;
                    std::optional<themezer::Error> putError;
                    if (!outdated::replace(*staged, final, others, replaced,
                                           [&putError](const std::string& from, const std::string& to) {
                                               auto result = updates::replace(from, to);
                                               if (!result)
                                                   putError = result.error();
                                               return bool(result);
                                           }))
                    {
                        fail(putError.value_or(themezer::storageError(final)));
                        continue;
                    }
                    for (const std::string& from : replaced)
                        result.moves.emplace_back(from, final);
                    result.keys.push_back(step.key);
                }
                if (result.cancelled)
                    break;
                if (failedSteps > 0)
                {
                    ++result.failed;
                    continue;
                }
                // the files are updated and their version doesn't depend on location: a failed move is left
                for (const auto& [from, to] : plan.takeOut)
                {
                    // one of that name in the folder above stays where it is
                    if (access(to.c_str(), F_OK) != 0 && rename(from.c_str(), to.c_str()) == 0)
                        result.moves.emplace_back(from, to);
                    else
                        log::info("Item updates: %s stays in its folder", from.c_str());
                }
                if (const auto& [from, to] = plan.rename;
                    !from.empty() && access(to.c_str(), F_OK) != 0 && rename(from.c_str(), to.c_str()) == 0)
                    result.moves.emplace_back(from, to);
                result.keys.push_back(plan.key);
            }
            progress.set(total, total);
            return result;
        },
        [count, name, installedCopies](UpdateResult result) {
            // what was queued from a file that moved, and what was installed from it, say where it is now
            for (const auto& [from, to] : result.moves)
                installs::moved(from, to);
            if (!result.moves.empty())
                installed::moved(result.moves);
            // what comes off the list is what's updated: a pack's themes are on it too, and count for themselves
            const size_t listed = itemupdates::count();
            itemupdates::forget(result.keys);
            const size_t updated = listed - itemupdates::count();
            local::Library::get().rescan();
            if (result.cancelled)
            {
                // the forms are by the whole count, the second {}
                ui::toast(updated == 0 ? std::string(tr("Cancelled"))
                                       : format(trPlural("Cancelled after {} of {} item", "Cancelled after {} of {} items",
                                                         count),
                                                {std::to_string(updated), std::to_string(count)}),
                          ui::ToastKind::Warning);
                return;
            }
            if (result.failed > 0)
            {
                showError(trn("{} item didn't update", "{} items didn't update", result.failed), result.firstError,
                          true);
                return;
            }
            // installing is what puts a file on the console: the one installed now is the old
            const std::string done =
                count == 1 ? trf("“{}” is updated", name) : trn("{} item updated", "{} items updated", updated);
            ui::toast(installedCopies ? trf("{}. The installed copy changes when you install it again", done) : done,
                      ui::ToastKind::Success);
        });
    scenes().push(std::move(overlay));
}

// Asks, for each part of the HOME Menu with more than one theme in the pack, which one, then goes on with the choice.
void choosePackThemes(std::shared_ptr<Item> pack, std::shared_ptr<std::map<int, std::vector<int>>> byTarget,
                      std::shared_ptr<std::vector<int>> chosen, std::map<int, std::vector<int>>::iterator at,
                      std::function<void()> then)
{
    while (at != byTarget->end() && at->second.size() == 1)
    {
        chosen->push_back(at->second.front());
        ++at;
    }
    if (at == byTarget->end())
    {
        then();
        return;
    }
    std::vector<ui::Action> actions;
    for (int index : at->second)
    {
        const Item& theme = pack->themes[static_cast<size_t>(index)];
        auto next = std::next(at);
        actions.push_back({Icon::Theme, theme.name, trf("by {}", theme.creator), true, false,
                           [pack, byTarget, chosen, next, index, then] {
                               chosen->push_back(index);
                               choosePackThemes(pack, byTarget, chosen, next, then);
                           }});
    }
    scenes().emplace<ui::ActionSheet>(trf("Which {} theme?", themezer::targetLabel(at->first)),
                                      std::move(actions), accentOf(themezer::Kind::Packs).solid);
}

// Leaves, to NXThemes Installer when something's queued: not with more than the loader can pass on to it.
void exitApp()
{
    const char* installer = installs::installerPath();
    if (installer && installs::queuedCount() > 0 && installs::installerArgs(installer).size() > installs::kMaxArgs)
    {
        scenes().emplace<ui::Dialog>(Icon::Warning, color::kWarning, tr("Too much to install at once"),
                                     tr("The queued files' names are too long for NXThemes Installer to take all at "
                                        "once. Take some out of the queue, and install them next time."));
        return;
    }
    if (installer && installs::queuedCount() > 0)
    {
        if (auto copied = installs::copyForInstaller(); !copied)
        {
            showError(tr("Couldn't prepare the install"), copied.error());
            return;
        }
    }
    App::get().quit(true);
}

// Which of the pack's themes to install, one for each part (asked where it has more than one), then whether to
// replace what's queued already; go gets the indexes of the ones chosen.
void choosePack(Item pack, std::function<void(std::vector<int>)> go)
{
    auto byTarget = std::make_shared<std::map<int, std::vector<int>>>();
    for (size_t i = 0; i < pack.themes.size(); ++i)
    {
        if (pack.themes[i].target >= 0)
            (*byTarget)[pack.themes[i].target].push_back(static_cast<int>(i));
    }
    if (byTarget->empty())
    {
        ui::toast(tr("This pack has no themes to install"), ui::ToastKind::Warning);
        return;
    }
    auto shared = std::make_shared<Item>(std::move(pack));
    auto chosen = std::make_shared<std::vector<int>>();
    choosePackThemes(shared, byTarget, chosen, byTarget->begin(), [shared, chosen, go] {
        int replaced = 0;
        for (int index : *chosen)
            replaced += installs::queued(installs::slotOf(shared->themes[static_cast<size_t>(index)])) ? 1 : 0;
        if (replaced == 0)
        {
            go(*chosen);
            return;
        }
        scenes().emplace<ui::Dialog>(
            Icon::Queue, color::kWarning, tr("Replace queued installs?"),
            trn("This replaces {} install already queued.", "This replaces {} installs already queued.", replaced),
            std::vector<ui::DialogButton>{{tr("Keep them"), nullptr}, {tr("Replace"), [chosen, go] { go(*chosen); }}});
    });
}

} // namespace

bool canInstall()
{
    return installs::installerPath() != nullptr;
}

namespace
{
constexpr const char* kInstallerUrl =
    "https://github.com/exelix11/SwitchThemeInjector/releases/latest/download/NXThemesInstaller.nro";
constexpr const char* kInstallerPath = "/switch/NXThemesInstaller.nro";

void downloadInstaller()
{
    scenes().push(ui::ProgressOverlay::start<std::expected<void, themezer::Error>>(
        {tr("Downloading NXThemes Installer"), true, color::kPrimary},
        [](ui::TaskProgress& progress, const CancelToken& token) -> std::expected<void, themezer::Error> {
            auto done = themezer::download(kInstallerUrl, kInstallerPath, token, &progress.download);
            if (done && !version::isNro(kInstallerPath))
            {
                unlink(kInstallerPath);
                return std::unexpected(
                    themezer::trError("What came wasn't NXThemes Installer. Try again later.",
                                      themezer::ErrorKind::InvalidData, {}));
            }
            return done;
        },
        [](std::expected<void, themezer::Error> result) {
            if (result)
                ui::toast(tr("NXThemes Installer is ready"), ui::ToastKind::Success);
            else
                showError(tr("Couldn't download NXThemes Installer"), result.error());
        }));
}
} // namespace

void offerInstaller()
{
    scenes().emplace<ui::Dialog>(
        Icon::Download, color::kPrimary, tr("Download NXThemes Installer?"),
        tr("Themezer-NX installs themes with NXThemes Installer, which isn't on the SD card. It's downloaded from its "
           "releases on GitHub to sd:/switch/NXThemesInstaller.nro."),
        std::vector<ui::DialogButton>{{tr("Not now"), nullptr}, {tr("Download"), [] { downloadInstaller(); }}});
}

namespace
{
bool keyboardUp = false;
} // namespace

bool tookKeyboard()
{
    return std::exchange(keyboardUp, false);
}

std::optional<std::string> askText(const char* guide, const std::string& initial, size_t maxLength)
{
    if (std::optional<std::string> answer; autopilot::answers(answer))
        return answer;
    keyboardUp = true;
    SwkbdConfig config;
    if (R_FAILED(swkbdCreate(&config, 0)))
        return std::nullopt;
    std::string out(maxLength + 1, '\0');
    swkbdConfigMakePresetDefault(&config);
    swkbdConfigSetGuideText(&config, guide);
    swkbdConfigSetInitialText(&config, initial.c_str());
    swkbdConfigSetStringLenMax(&config, static_cast<u32>(maxLength));
    session::holdWatch(true);
    const Result result = swkbdShow(&config, out.data(), out.size());
    session::holdWatch(false);
    swkbdClose(&config);
    if (R_FAILED(result))
        return std::nullopt;
    out.resize(std::strlen(out.c_str()));
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    while (!out.empty() && out.front() == ' ')
        out.erase(out.begin());
    return out;
}

themezer::Item localItem(const library::Entry& entry)
{
    Item item;
    item.kind = entry.kind == library::Kind::Splash ? themezer::Kind::Splashes : themezer::Kind::Themes;
    // a file that isn't from Themezer goes by its path (see installs::queue)
    item.id = entry.themezerId.empty() ? "file:" + entry.path : entry.themezerId;
    item.name = entry.name;
    item.creator = entry.author;
    item.target = entry.target;
    return item;
}

void unqueueAndSay(int slot)
{
    const installs::Queued* queued = installs::queued(slot);
    if (!queued)
        return;
    const std::string name = queued->name;
    installs::unqueue(slot);
    sfx::play(sfx::Sound::Back);
    ui::toast(trf("“{}” won't be installed", name));
}

void unqueueAndSay(const std::vector<int>& slots)
{
    if (slots.size() == 1)
    {
        unqueueAndSay(slots.front());
        return;
    }
    for (int slot : slots)
        installs::unqueue(slot);
    sfx::play(sfx::Sound::Back);
    ui::toast(trn("{} theme won't be installed", "{} themes won't be installed", slots.size()));
}

void openLocal(const library::Entry& entry)
{
    scenes().emplace<LocalDetailsScene>(entry.path);
}

void installLocal(const library::Entry& entry)
{
    if (!canInstall())
    {
        offerInstaller();
        return;
    }
    library::Entry known = entry;
    log::info("install: %s", known.path.c_str());
    if (!validateLocal(known))
        return;
    queueAndSay(localItem(known), known.path);
}

void openLocalPack(const std::string& dir)
{
    scenes().emplace<LocalPackScene>(dir);
}

void openPackOf(const library::Entry& theme)
{
    scenes().emplace<LocalPackScene>(theme.path.substr(0, theme.path.rfind('/')),
                                     std::vector<ui::Crumb>{modeCrumb(false), sectionCrumb(themezer::Kind::Packs)});
}

void installLocalPack(const std::string& dir)
{
    local::Library& library = local::Library::get();
    const local::Pack* found = library.findPack(dir);
    if (!found || found->themes.empty())
        return;
    if (!canInstall())
    {
        offerInstaller();
        return;
    }
    Item pack;
    std::vector<std::string> paths;
    for (size_t index : found->themes)
    {
        library::Entry theme = library.entries()[index];
        log::info("install: %s", theme.path.c_str());
        if (!validateLocal(theme))
            return;
        pack.themes.push_back(localItem(theme));
        paths.push_back(theme.path);
    }
    auto themes = std::make_shared<std::vector<Item>>(pack.themes);
    choosePack(std::move(pack), [themes, paths](std::vector<int> chosen) {
        for (int index : chosen)
        {
            const Item& theme = (*themes)[static_cast<size_t>(index)];
            installs::queue(installs::slotOf(theme), paths[static_cast<size_t>(index)], theme);
        }
        ui::toast(queuedMessage(chosen.size()), ui::ToastKind::Success);
    });
}

void deleteLocalPack(const std::string& dir)
{
    const local::Pack* pack = local::Library::get().findPack(dir);
    if (!pack)
        return;
    const size_t count = pack->themes.size();
    scenes().emplace<ui::Dialog>(
        Icon::Trash, color::kDanger, trf("Delete “{}”?", pack->name),
        trn("This deletes its {} theme from the SD card.", "This deletes its {} themes from the SD card.", count),
        std::vector<ui::DialogButton>{
            {tr("Keep it"), nullptr},
            {tr("Delete"),
             [dir] {
                 const auto ok = local::Library::get().removePack(dir);
                 // what was queued from it has nothing to install any more
                 for (int slot = 0; slot < installs::kSlotCount; ++slot)
                 {
                     const installs::Queued* queued = installs::queued(slot);
                     if (queued && queued->path.starts_with(dir + "/") && !installs::exists(queued->path))
                         installs::unqueue(slot);
                 }
                 if (!ok)
                 {
                     showError(tr("Couldn't delete it"), ok.error());
                     return;
                 }
                 sfx::play(sfx::Sound::Back);
                 ui::toast(tr("Deleted"));
             },
             true}});
}

void showOnThemezer(const std::string& id, std::optional<themezer::Kind> localKind)
{
    scenes().push(ui::ProgressOverlay::start<std::expected<Item, themezer::Error>>(
        {tr("Looking it up"), true, color::kPrimary},
        [id, localKind](ui::TaskProgress&, const CancelToken& token) { return themezer::lookupId(id, token, localKind); },
        [](std::expected<Item, themezer::Error> result) {
            if (result)
                openFound(*result);
            else
                showError(tr("Couldn't look it up"), result.error());
        }));
}

void viewLocal(const library::Entry& entry)
{
    scenes().emplace<PictureScene>([entry] { return localPicture(entry, static_cast<int>(metric::kWidth), false); });
}

void deleteLocal(const library::Entry& entry)
{
    const std::string path = entry.path;
    const int slot = entry.kind == library::Kind::Splash ? installs::kSplashSlot : entry.target;
    scenes().emplace<ui::Dialog>(
        Icon::Trash, color::kDanger, trf("Delete “{}”?", entry.name), tr("This deletes the file from the SD card."),
        std::vector<ui::DialogButton>{
            {tr("Keep it"), nullptr},
            {tr("Delete"),
             [path, slot] {
                 local::Library& library = local::Library::get();
                 const auto& entries = library.entries();
                 for (size_t i = 0; i < entries.size(); ++i)
                 {
                     if (entries[i].path != path)
                         continue;
                     if (auto removed = library.remove(i); !removed)
                     {
                         showError(tr("Couldn't delete it"), removed.error());
                         return;
                     }
                     // queued, it isn't any more: there's nothing to install
                     if (const installs::Queued* queued = installs::queued(slot); queued && queued->path == path)
                         installs::unqueue(slot);
                     sfx::play(sfx::Sound::Back);
                     ui::toast(tr("Deleted"));
                     return;
                 }
             },
             true}});
}

void uninstallPart(int slot)
{
    const bool splash = slot == installs::kSplashSlot;
    const installed::Part& part = installed::part(slot);
    const std::string title = !part.name.empty() ? trf("Uninstall “{}”?", part.name)
                              : splash           ? std::string(tr("Uninstall the splash?"))
                                                 : trf("Uninstall the {} theme?", installs::slotLabel(slot));
    scenes().emplace<ui::Dialog>(
        Icon::Trash, color::kDanger, title,
        splash ? std::string(tr("Hekate's own splash comes back after a restart."))
               : trf("Nintendo's {} comes back after a restart.", installs::slotLabel(slot)),
        std::vector<ui::DialogButton>{{tr("Keep it"), nullptr},
                                      {tr("Uninstall"),
                                       [slot] {
                                           if (auto removed = installed::uninstall(slot); removed)
                                               ui::toast(tr("Uninstalled: restart the console to see the change"),
                                                         ui::ToastKind::Success);
                                           else
                                               showError(tr("Couldn't uninstall it"), removed.error());
                                       },
                                       true}});
}

void openItem(const Item& item)
{
    if (item.kind == themezer::Kind::Packs)
        scenes().emplace<PackScene>(item);
    else
        scenes().emplace<DetailsScene>(item);
}

void openFound(const Item& item)
{
    std::vector<ui::Crumb> trail{modeCrumb(true), sectionCrumb(item.kind)};
    if (item.kind == themezer::Kind::Packs)
        scenes().emplace<PackScene>(item, std::move(trail));
    else
        scenes().emplace<DetailsScene>(item, std::move(trail));
}

void install(const Item& item, bool save)
{
    if (!canInstall())
    {
        offerInstaller();
        return;
    }
    if (installs::slotOf(item) < 0)
    {
        showError(tr("Couldn't install it"),
                  themezer::trError("This theme doesn't say which part of the HOME Menu it's for.",
                                    themezer::ErrorKind::InvalidData, {}));
        return;
    }
    if (const std::string there = onSdCard(item); !there.empty())
    {
        queueAndSay(item, there);
        return;
    }
    if (!save)
    {
        const std::string path = installs::temporaryPath(item);
        if (installs::exists(path))
        {
            queueAndSay(item, path);
            return;
        }
        scenes().push(ui::ProgressOverlay::start<std::expected<void, themezer::Error>>(
            {trf("Downloading {}", item.name), true, accentOf(item.kind).solid},
            [url = item.downloadUrl, path](ui::TaskProgress& progress, const CancelToken& token) {
                return themezer::download(url, path, token, &progress.download);
            },
            [item, path](std::expected<void, themezer::Error> result) {
                if (result)
                    queueAndSay(item, path);
                else
                    showError(tr("Couldn't download it"), result.error());
            }));
        return;
    }
    scenes().push(ui::ProgressOverlay::start<std::expected<std::string, themezer::Error>>(
        {trf("Downloading {}", item.name), true, accentOf(item.kind).solid},
        [url = item.downloadUrl, folder = folderFor(item), file = fileFor(item)](ui::TaskProgress& progress,
                                                                                  const CancelToken& token) {
            return themezer::downloadInto(url, folder, file, token, &progress.download);
        },
        [item](std::expected<std::string, themezer::Error> result) {
            local::Library::get().rescan();
            if (result)
                queueAndSay(item, *result);
            else
                showError(tr("Couldn't download it"), result.error());
        }));
}

void download(const Item& item)
{
    if (!onSdCard(item).empty())
    {
        ui::toast(trf("“{}” is on the SD card already", item.name));
        return;
    }
    scenes().push(ui::ProgressOverlay::start<std::expected<std::string, themezer::Error>>(
        {trf("Downloading {}", item.name), true, accentOf(item.kind).solid},
        [url = item.downloadUrl, folder = folderFor(item), file = fileFor(item)](ui::TaskProgress& progress,
                                                                                  const CancelToken& token) {
            return themezer::downloadInto(url, folder, file, token, &progress.download);
        },
        [name = item.name](std::expected<std::string, themezer::Error> result) {
            local::Library::get().rescan();
            if (result)
                ui::toast(trf("“{}” is saved on the SD card", name), ui::ToastKind::Success);
            else
                showError(tr("Couldn't download it"), result.error());
        }));
}

void installPack(const Item& pack, bool save)
{
    if (!canInstall())
    {
        offerInstaller();
        return;
    }
    choosePack(pack, [pack, save](std::vector<int> chosen) { runPackDownloads(pack, std::move(chosen), true, save); });
}

void downloadPack(const Item& pack)
{
    std::vector<int> all;
    for (size_t i = 0; i < pack.themes.size(); ++i)
        all.push_back(static_cast<int>(i));
    if (all.empty())
    {
        ui::toast(tr("This pack has no themes"), ui::ToastKind::Warning);
        return;
    }
    runPackDownloads(pack, all, false, true);
}

namespace
{
// The language setting's choices: the console's, then each of core/strings' languages in its own name. One that isn't
// the language in use applies when the app starts again: the texts on screen and the workers' are made already.
void chooseLanguage()
{
    const std::string setting = App::get().config().language;
    std::vector<ui::Action> actions;
    int current = 0;
    const auto choose = [](std::string code) {
        Config& config = App::get().config();
        if (code == config.language)
            return;
        config.language = std::move(code);
        config.save();
        const std::string_view chosen = chosenLanguage(config.language, App::get().systemLanguage());
        if (chosen == language())
            return;
        // closing with installs queued hands over to NXThemes Installer instead
        if (!App::get().canRestart() || installs::queuedCount() > 0)
        {
            ui::toast(tr("The new language shows when Themezer-NX starts again"));
            return;
        }
        // asked in the language it restarts into
        scenes().emplace<ui::Dialog>(
            Icon::Globe, color::kPrimary, trIn("Restart Themezer-NX?", chosen),
            trIn("The new language shows when Themezer-NX starts again", chosen),
            std::vector<ui::DialogButton>{{trIn("Later", chosen), nullptr},
                                          {trIn("Restart now", chosen), [] { App::get().restart(); }}});
    };
    ui::Action system{Icon::Globe, tr("System"), tr("The console's language"), true, false, [choose] { choose(""); }};
    system.checked = !languageName(setting);
    actions.push_back(std::move(system));
    for (const Language& option : kLanguages)
    {
        ui::Action action{Icon::Globe, option.name, "", true, false, [choose, code = option.code] { choose(code); }};
        action.checked = setting == option.code;
        if (action.checked)
            current = static_cast<int>(actions.size());
        actions.push_back(std::move(action));
    }
    scenes().emplace<ui::ActionSheet>(tr("Language"), std::move(actions), color::kPrimary, current);
}
} // namespace

void openSettings()
{
    const auto box = [](bool on) { return on ? Icon::SquareCheck : Icon::Square; };
    std::vector<ui::Action> actions;
    ui::Action music{box(App::get().config().music), tr("Music")};
    music.toggle = [box](ui::Action& action) {
        Config& config = App::get().config();
        config.music = !config.music;
        config.save();
        App::get().applyConfig();
        action.icon = box(config.music);
    };
    ui::Action sounds{box(App::get().config().sfx), tr("Sound effects")};
    sounds.toggle = [box](ui::Action& action) {
        Config& config = App::get().config();
        config.sfx = !config.sfx;
        config.save();
        App::get().applyConfig();
        action.icon = box(config.sfx);
    };
    actions.push_back(std::move(music));
    actions.push_back(std::move(sounds));
    ui::Action updates{box(App::get().config().updateCheck), tr("Check for item updates")};
    updates.toggle = [box](ui::Action& action) {
        Config& config = App::get().config();
        config.updateCheck = !config.updateCheck;
        config.save();
        action.icon = box(config.updateCheck);
    };
    actions.push_back(std::move(updates));
    ui::Action appUpdates{box(App::get().config().appUpdateCheck), tr("Check for app updates"),
                          tr("Asks GitHub for new versions of Themezer-NX and NXThemes Installer at start")};
    appUpdates.toggle = [box](ui::Action& action) {
        Config& config = App::get().config();
        config.appUpdateCheck = !config.appUpdateCheck;
        config.save();
        action.icon = box(config.appUpdateCheck);
    };
    actions.push_back(std::move(appUpdates));
    const char* language = languageName(App::get().config().language);
    actions.push_back({Icon::Globe, tr("Language"), language ? language : tr("System (the console's language)"), true,
                       false, chooseLanguage});
    scenes().emplace<ui::ActionSheet>(tr("Settings"), std::move(actions), color::kPrimary);
}

void openId()
{
    const auto typed = askText(tr("ID (find it on themezer.net)"), "", 64);
    if (!typed || typed->empty())
        return;
    const std::string id = *typed;
    scenes().push(ui::ProgressOverlay::start<std::expected<Item, themezer::Error>>(
        {trf("Looking up {}", id), true, color::kPrimary},
        [id](ui::TaskProgress&, const CancelToken& token) { return themezer::lookupId(id, token); },
        [](std::expected<Item, themezer::Error> result) {
            if (result)
                openFound(*result);
            else if (result.error().kind == themezer::ErrorKind::NotFound)
                scenes().emplace<ui::Dialog>(Icon::SearchEmpty, color::kTextDim, tr("Nothing found"),
                                             result.error().message);
            else
                showError(tr("Couldn't look it up"), result.error());
        }));
}

void openQueue()
{
    const int count = installs::queuedCount();
    if (count == 0)
    {
        ui::toast(tr("Nothing is queued yet. Install a theme or a splash to queue it."));
        return;
    }
    // what's queued, each with its part's icon; then leaving to install them, last, so a quick A doesn't
    std::vector<ui::Action> actions;
    for (int slot = 0; slot < installs::kSlotCount; ++slot)
    {
        const installs::Queued* queued = installs::queued(slot);
        if (!queued)
            continue;
        actions.push_back({slot == installs::kSplashSlot ? Icon::Splash : targetIcon(slot), queued->name,
                           trf("{} · A cancels its install", installs::slotLabel(slot)), true, false,
                           [slot] { unqueueAndSay(slot); }});
    }
    actions.push_back({Icon::Power, tr("Exit and install"), tr("Themezer-NX closes and NXThemes Installer installs them"),
                       canInstall(), false, exitApp, nullptr, ui::key::kPlus});
    scenes().emplace<ui::ActionSheet>(trf("Queued installs ({})", std::to_string(count)), std::move(actions),
                                      color::kPrimary, 0);
}

namespace
{
// A release's .nro, downloaded to staged: kept only when it's an app and as big as GitHub said, so a cut download
// never takes the old one's place.
std::expected<void, themezer::Error> downloadNro(const updates::Release& release, const std::string& staged,
                                                 ui::TaskProgress& progress, const CancelToken& token)
{
    if (auto done = themezer::download(release.url, staged, token, &progress.download); !done)
        return done;
    struct stat info;
    const bool whole = release.size == 0 ||
                       (stat(staged.c_str(), &info) == 0 && static_cast<uint64_t>(info.st_size) == release.size);
    if (whole && version::isNro(staged.c_str()))
        return {};
    unlink(staged.c_str());
    return std::unexpected(
        themezer::trError("What came wasn't the whole app. Try again later.", themezer::ErrorKind::InvalidData, {}));
}

void updateApp()
{
    const updates::Release* found = updates::available(updates::Program::App);
    if (!found)
        return;
    const updates::Release release = *found;
    const std::string staged = App::get().updatePath();
    scenes().push(ui::ProgressOverlay::start<std::expected<void, themezer::Error>>(
        {trf("Updating Themezer-NX to {}", release.version), true, color::kPrimary},
        [release, staged](ui::TaskProgress& progress, const CancelToken& token) {
            return downloadNro(release, staged, progress, token);
        },
        [release](std::expected<void, themezer::Error> result) {
            if (!result)
            {
                showError(trf("Couldn't download Themezer-NX {}", release.version), result.error());
                return;
            }
            updates::done(updates::Program::App);
            // it goes in place as the app closes: at once, into the new version; with installs queued, on the way
            // out to NXThemes Installer, and it opens the next time
            const bool restart = installs::queuedCount() == 0;
            App::get().updateOnExit(restart);
            if (restart)
                App::get().quit();
            else
                ui::toast(trf("Themezer-NX {} is ready: it opens the next time you start it", release.version),
                          ui::ToastKind::Success);
        }));
}

void updateInstaller()
{
    const updates::Release* found = updates::available(updates::Program::Installer);
    const char* installed = installs::installerPath();
    if (!found || !installed)
        return;
    const updates::Release release = *found;
    const std::string path = installed;
    scenes().push(ui::ProgressOverlay::start<std::expected<void, themezer::Error>>(
        {trf("Updating NXThemes Installer to {}", release.version), true, color::kPrimary},
        [release, path](ui::TaskProgress& progress, const CancelToken& token) -> std::expected<void, themezer::Error> {
            const std::string staged = path + ".new";
            if (auto done = downloadNro(release, staged, progress, token); !done)
                return done;
            if (auto put = updates::replace(staged, path); !put)
                return std::unexpected(put.error());
            return {};
        },
        [release](std::expected<void, themezer::Error> result) {
            if (!result)
            {
                showError(tr("Couldn't update NXThemes Installer"), result.error());
                return;
            }
            updates::done(updates::Program::Installer);
            ui::toast(trf("NXThemes Installer {} is installed", release.version), ui::ToastKind::Success);
        }));
}
void confirmUpdate(updates::Program program)
{
    const auto* release = updates::available(program);
    if (!release)
        return;
    auto& dialog = scenes().emplace<ui::Dialog>(
        Icon::Refresh, color::kPrimary,
        program == updates::Program::App ? trf("Version {} is available", release->version)
                                         : trf("NXThemes Installer {} is available", release->version),
        trf("You have version {}", release->current),
        std::vector<ui::DialogButton>{{tr("Not now"), nullptr},
            {tr("Install"), [program] {
                if (program == updates::Program::App)
                    updateApp();
                else
                    updateInstaller();
            }}});
    if (!release->notes.empty())
        dialog.setNotes(trf("Version {}", release->version), release->notes);
}
} // namespace

void openUpdates()
{
    std::vector<ui::Action> actions;
    if (const updates::Release* app = updates::available(updates::Program::App))
        actions.push_back({Icon::Refresh, "Themezer-NX " + app->version, // i18n: English (names)
                           trf("You have {}. Themezer-NX restarts into it.", app->current), true, false,
                           [] { confirmUpdate(updates::Program::App); }});
    if (const updates::Release* installer = updates::available(updates::Program::Installer))
        actions.push_back({Icon::Refresh, "NXThemes Installer " + installer->version, // i18n: English (names)
                           trf("You have {}.", installer->current), true, false,
                           [] { confirmUpdate(updates::Program::Installer); }});
    const auto& items = itemupdates::found();
    if (!items.empty())
    {
        actions.push_back({Icon::Download, trf("Update all ({})", std::to_string(items.size())),
                           tr("Each is downloaded again and takes the place of the old file."), true, false,
                           [] { updateItems(itemupdates::found()); }});
        for (const Item& item : items)
            actions.push_back({iconOf(item.kind), item.name, itemupdates::describe(item), true, false,
                               [item] { updateItems({item}); }});
    }
    if (actions.empty())
    {
        ui::toast(tr("Everything is up to date"));
        return;
    }
    scenes().emplace<ui::ActionSheet>(tr("Updates"), std::move(actions), color::kPrimary, 0);
}

void updateItems(const std::vector<Item>& items)
{
    // a check that's still running would find what's updated now as old as it was
    if (itemupdates::checking())
    {
        ui::toast(tr("Still checking for updates. Try again in a moment."), ui::ToastKind::Warning);
        return;
    }
    auto plans = itemupdates::plan(items);
    if (plans.empty())
    {
        ui::toast(tr("That isn't on the SD card any more"), ui::ToastKind::Warning);
        return;
    }
    runUpdates(std::move(plans), items.size(), std::any_of(items.begin(), items.end(), installedCopy));
}

std::optional<ui::Action> updateAction(themezer::Kind kind, const std::string& id)
{
    const Item* newer = itemupdates::find(kind, id);
    if (!newer)
        return std::nullopt;
    return ui::Action{Icon::Download, tr("Update"), itemupdates::describe(*newer), true, false,
                      [item = *newer] { updateItems({item}); }};
}

void checkForUpdates()
{
    if (!local::Library::get().scanned())
    {
        ui::toast(tr("Still reading the SD card"));
        return;
    }
    if (itemupdates::checking())
    {
        ui::toast(tr("Already checking"));
        return;
    }
    ui::toast(tr("Checking the SD card's items for updates"));
    itemupdates::check([](const std::expected<size_t, themezer::Error>& result) {
        if (!result)
        {
            if (result.error().kind != themezer::ErrorKind::Cancelled)
                showError(tr("Couldn't check for updates"), result.error());
            return;
        }
        if (*result == 0)
            ui::toast(tr("Everything on the SD card is up to date"));
        else
            openUpdates();
    });
}

void openMenu()
{
    const int queued = installs::queuedCount();
    std::vector<ui::Action> actions;
    if (queued > 0)
        actions.push_back(
            {Icon::Queue, trf("Queued installs ({})", std::to_string(queued)), "", true, false, [] { openQueue(); }});
    if (const int newer = updates::availableCount() + static_cast<int>(itemupdates::count()); newer > 0)
        actions.push_back(
            {Icon::Refresh, trf("Updates ({})", std::to_string(newer)), "", true, false, [] { openUpdates(); }});
    actions.push_back({Icon::Search, tr("Check themes for updates"), "", true, false, [] { checkForUpdates(); }});
    actions.push_back({Icon::Settings, tr("Settings"), "", true, false, [] { openSettings(); }});
    actions.push_back({Icon::Info, tr("About and licenses"), "", true, false, [] { openAbout(); }});
    actions.push_back({Icon::Power,
                       queued > 0 && canInstall() ? trf("Exit and install ({})", std::to_string(queued))
                                                  : std::string(tr("Exit")),
                       "",
                       true, false, exitApp, nullptr, ui::key::kPlus});
    scenes().emplace<ui::ActionSheet>("Themezer", std::move(actions), color::kPrimary); // i18n: English (the name)
}

#ifdef TZ_DESKTOP
void testUpdate(const std::string& mode)
{
    const auto program = mode == "installer" ? updates::Program::Installer : updates::Program::App;
    updates::Release release{"4.2.0", "http://127.0.0.1:18769/update.nro", 0, "4.0.0", {}};
    if (mode != "empty")
    {
        release.notes = "## What's Changed\r\n\r\n";
        for (int i = 1; i <= 18; ++i)
            release.notes += "* Improve feature " + std::to_string(i) + " by @contributor in https://github.com/ThemezerNX/Themezer-NX/pull/" + std::to_string(i) + "\r\n";
        release.notes += "\r\n## New Contributors\r\n* @new-user made their first contribution.\r\n";
    }
    updates::setTestRelease(program, std::move(release));
    openUpdates();
}

void testLocalFile(const std::string& path)
{
    library::Entry entry;
    entry.path = path;
    entry.fileName = path.substr(path.rfind('/') + 1);
    entry.name = entry.fileName;
    if (path.ends_with(".bmp")) entry.kind = library::Kind::Splash;
    log::info("install: %s", path.c_str());
    if (validateLocal(entry)) queueAndSay(localItem(entry), path);
}

void testDownload(const std::string& url)
{
    jobs::run(jobs::Lane::Network, [url] {
        net::Progress progress;
        auto result = themezer::download(url, "/Themes/ThemezerNX/local-test.nxtheme", CancelToken{}, &progress);
        jobs::post([result] { if (!result) showError(tr("Couldn't download it"), result.error()); });
    });
}

void testError(bool network)
{
    showError(tr("Couldn't load the theme"),
              {network ? "Couldn't reach Themezer. Check the console's internet connection and try again."
                       : "The theme file couldn't be understood.",
               network ? "Connection refused" : "/Themes/ThemezerNX/example.nxtheme",
               network ? themezer::ErrorKind::Network : themezer::ErrorKind::InvalidData});
}
#endif
} // namespace tz::scenes
