#include "services/themezer.hpp"

#include "core/strings.hpp"
#include "sys/log.hpp"
#include "sys/files.hpp"
#include "services/updates.hpp"
#include "domain/names.hpp"
#include "libs/cJSON.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>

namespace tz::themezer
{

namespace
{

constexpr const char* kApi = "https://api.themezer.net/graphql";
constexpr long kJsonTimeout = 20;

// the API's names, which stay English (i18n: English marks a line and the next for tools/i18n.py)
constexpr const char* kTargetApiNames[kTargetCount] = { // i18n: English
    "ResidentMenu", "Entrance", "Flaunch", "Set", "Psl", "MyPage", "Notification"};
constexpr const char* kSortApiNames[] = {"Trending", "Created", "Updated", "Downloads", "Saves"}; // i18n: English

#define THEME_FIELDS                                                                                                  \
    "hexId creator{username} name description createdAt updatedAt downloadCount saveCount target "                   \
    "layout{name creator{username}} screenshotThumbHash screenshotPreview{hdUrl thumbUrl} downloadUrl"
#define SPLASH_FIELDS                                                                                                 \
    "hexId creator{username} name description createdAt updatedAt downloadCount saveCount previewThumbHash "          \
    "preview{hdUrl thumbUrl} downloadUrl"
#define PACK_FIELDS                                                                                                   \
    "hexId creator{username} name description updatedAt downloadCount saveCount collageThumbHash "                   \
    "collagePreview{hdUrl thumbUrl} themes{" THEME_FIELDS "}"
#define PAGE_ARGS "paginationArgs:$paginationArgs,sort:$sort,order:$order,query:$query,isNSFW:false"
#define PAGE_INFO "pageInfo{itemCount limit page pageCount}"

constexpr const char* kPacksQuery =
    "query Packs($paginationArgs:PaginationInput,$sort:ItemSort,$order:SortOrder,$query:String){switch{packs(" PAGE_ARGS
    "){nodes{" PACK_FIELDS "}" PAGE_INFO "}}}";
constexpr const char* kThemesQuery =
    "query Themes($target:Target,$isPartOfPack:Boolean,$paginationArgs:PaginationInput,$sort:ItemSort,$order:SortOrder,"
    "$query:String){switch{themes(target:$target,isPartOfPack:$isPartOfPack," PAGE_ARGS "){nodes{" THEME_FIELDS " pack{hexId name creator{username}}}" PAGE_INFO "}}}";
constexpr const char* kSplashesQuery =
    "query Splashes($paginationArgs:PaginationInput,$sort:ItemSort,$order:SortOrder,$query:String){switch{splashes(" PAGE_ARGS
    "){nodes{" SPLASH_FIELDS "}" PAGE_INFO "}}}";

constexpr const char* kLookupQuery =
    "query LookupById($id:String!){switch{lookupById(id:$id){"
    "__typename ... on SwitchPack{" PACK_FIELDS "} "
    "... on SwitchTheme{" THEME_FIELDS " pack{hexId name creator{username}}} "
    "... on SwitchSplash{" SPLASH_FIELDS "} "
    "... on SwitchRemoteInstallTheme{author createdAt downloadUrl name id target} "
    "... on SwitchRemoteInstallSplash{author createdAt downloadUrl name id}}}}";

// Of an item asked about, when it has a newer version: what an update needs to download it and name it. Each item is
// asked in a field of its own (outdated::fields), which spreads this.
constexpr const char* kCheckUpdatesFragment =
    "fragment F on SwitchUpdatedItem{__typename "
    "... on SwitchTheme{hexId name creator{username} target layout{name creator{username}} updatedAt downloadUrl} "
    "... on SwitchSplash{hexId name creator{username} updatedAt downloadUrl} "
    "... on SwitchPack{hexId name creator{username} updatedAt downloadUrl "
    "themes{hexId name creator{username} target layout{name creator{username}} updatedAt downloadUrl}}}";

struct JsonDeleter
{
    void operator()(cJSON* json) const { cJSON_Delete(json); }
};
using Json = std::unique_ptr<cJSON, JsonDeleter>;

cJSON* get(const cJSON* object, const char* name)
{
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

std::string string(const cJSON* object, const char* name)
{
    const cJSON* item = get(object, name);
    return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

int number(const cJSON* object, const char* name)
{
    const cJSON* item = get(object, name);
    return cJSON_IsNumber(item) ? item->valueint : 0;
}

Preview preview(const cJSON* object, const char* field, const char* hashField)
{
    const cJSON* images = get(object, field);
    return {string(images, "hdUrl"), string(images, "thumbUrl"), string(object, hashField)};
}

void common(Item& item, const cJSON* node)
{
    item.id = string(node, "hexId");
    item.name = string(node, "name");
    item.creator = string(get(node, "creator"), "username");
    item.description = string(node, "description");
    item.createdAt = string(node, "createdAt");
    item.updatedAt = string(node, "updatedAt");
    item.downloadUrl = string(node, "downloadUrl");
    item.downloads = number(node, "downloadCount");
    item.saves = number(node, "saveCount");
}

Item parseTheme(const cJSON* node)
{
    Item item;
    item.kind = Kind::Themes;
    common(item, node);
    item.target = targetFromApi(string(node, "target").c_str());
    if (const cJSON* layout = get(node, "layout"); cJSON_IsObject(layout))
        item.layout = string(layout, "name") + " by " + string(get(layout, "creator"), "username"); // i18n: English
    item.preview = preview(node, "screenshotPreview", "screenshotThumbHash");
    if (const cJSON* pack = get(node, "pack"); cJSON_IsObject(pack))
    {
        item.packId = string(pack, "hexId");
        item.packName = string(pack, "name");
        item.packCreator = string(get(pack, "creator"), "username");
    }
    return item;
}

Item parseSplash(const cJSON* node)
{
    Item item;
    item.kind = Kind::Splashes;
    common(item, node);
    item.preview = preview(node, "preview", "previewThumbHash");
    return item;
}

Item parsePack(const cJSON* node)
{
    Item item;
    item.kind = Kind::Packs;
    common(item, node);
    item.preview = preview(node, "collagePreview", "collageThumbHash");
    const cJSON* theme = nullptr;
    cJSON_ArrayForEach(theme, get(node, "themes"))
    {
        Item child = parseTheme(theme);
        child.packId = item.id;
        child.packName = item.name;
        child.packCreator = item.creator;
        item.themes.push_back(std::move(child));
    }
    return item;
}

Item parseRemote(const cJSON* node, bool splash)
{
    Item item;
    item.kind = splash ? Kind::Splashes : Kind::Themes;
    item.remote = true;
    item.name = string(node, "name");
    item.creator = string(node, "author");
    item.createdAt = string(node, "createdAt");
    item.updatedAt = item.createdAt;
    item.downloadUrl = string(node, "downloadUrl");
    item.id = string(node, "id");
    if (!splash)
        item.target = targetFromApi(string(node, "target").c_str());
    return item;
}

// A pack, theme or splash by its __typename; nothing for any other.
std::optional<Item> parseNode(const cJSON* node)
{
    const std::string type = string(node, "__typename");
    if (type == "SwitchPack")
        return parsePack(node);
    if (type == "SwitchTheme")
        return parseTheme(node);
    if (type == "SwitchSplash")
        return parseSplash(node);
    return std::nullopt;
}

std::string apiErrorDetail(const cJSON* root);

// The API's own error in an answer, if it has one: the server's English message, shown as it is.
std::optional<Error> apiError(const cJSON* root)
{
    const std::string detail = apiErrorDetail(root);
    if (const cJSON* message = get(root, "message"); cJSON_IsNumber(get(root, "statusCode")) && cJSON_IsString(message))
        return Error{message->valuestring, detail, ErrorKind::Api, message->valuestring};
    if (const cJSON* errors = get(root, "errors"); cJSON_IsArray(errors))
    {
        const std::string message = string(cJSON_GetArrayItem(errors, 0), "message");
        if (message.empty())
            return trError("The server couldn't answer the request.", ErrorKind::Api, detail);
        return Error{message, detail, ErrorKind::Api, message};
    }
    return std::nullopt;
}

std::string apiErrorDetail(const cJSON* root)
{
    std::string detail;
    const cJSON* error = nullptr;
    cJSON_ArrayForEach(error, get(root, "errors"))
    {
        const std::string id = string(get(error, "extensions"), "errorId");
        if (!id.empty())
            detail += (detail.empty() ? "" : ", ") + id;
    }
    return detail;
}

// An answer the app can't read: its own bug or Themezer's, so worth a report.
Error wrongAnswer()
{
    return trError("Themezer's answer wasn't what the app expected. Try again later.", ErrorKind::InvalidData, {});
}

} // namespace

Error connectionError(const net::Response& response)
{
    const ErrorKind kind = response.outOfMemory ? ErrorKind::OutOfMemory
                           : response.cancelled() ? ErrorKind::Cancelled
                           : response.tls()      ? ErrorKind::Tls
                           : response.curlCode  ? ErrorKind::Network
                                                : ErrorKind::Server;
    if (response.curlCode == 0)
        return trError("Themezer's server had a problem (HTTP {}). Try again later.", kind, {},
                       std::to_string(response.status));
    if (response.outOfMemory)
        return trError("There isn't enough memory to finish this download.", kind, response.error);
    if (response.tls())
        return trError("Couldn't connect securely. Check the console's date and time in System Settings: a wrong clock "
                       "makes secure connections fail.",
                       kind, response.error);
    return trError("Couldn't reach Themezer. Check the console's internet connection and try again.", kind,
                   response.error);
}

namespace
{

std::string escapeJson(const std::string& text)
{
    Json value(cJSON_CreateString(text.c_str()));
    char* printed = value ? cJSON_PrintUnformatted(value.get()) : nullptr;
    std::string out = printed ? printed : "\"\"";
    cJSON_free(printed);
    return out;
}

std::expected<Json, Error> request(const char* query, const std::string& variables, const CancelToken& token)
{
    // variables is JSON already
    const std::string body = "{\"query\":" + escapeJson(query) + ",\"variables\":" + variables + "}";
    net::Response response = net::post(kApi, body, "application/json", &token, kJsonTimeout);
    if (response.curlCode != 0)
        return std::unexpected(connectionError(response));
    Json root(cJSON_ParseWithLength(reinterpret_cast<const char*>(response.body.data()), response.body.size()));
    if (!root)
        return std::unexpected(response.ok() ? wrongAnswer() : connectionError(response));
    if (auto error = apiError(root.get()))
    {
        log::error("API: %s (%s)", error->english.c_str(), error->detail.c_str());
        return std::unexpected(std::move(*error));
    }
    if (!response.ok())
        return std::unexpected(connectionError(response));
    return root;
}

// The folders path goes in, or the error of the one that can't be made.
std::optional<Error> makeFolders(const std::string& path)
{
    for (size_t slash = path.find('/', 1); slash != std::string::npos; slash = path.find('/', slash + 1))
    {
        const std::string folder = path.substr(0, slash);
        const unsigned before = fsResult();
        if (mkdir(folder.c_str(), 0777) != 0 && errno != EEXIST)
            return storageError(folder, errno, "folder", before); // i18n: English
    }
    return std::nullopt;
}

} // namespace

const char* targetLabel(int target)
{
    switch (target)
    {
    case 0:
        return tr("Home Menu");
    case 1:
        return tr("Lockscreen");
    case 2:
        return tr("All Apps");
    case 3:
        return tr("Settings");
    case 4:
        return tr("Player Selection");
    case 5:
        return tr("User Page");
    case 6:
        return tr("News");
    default:
        return tr("Unknown");
    }
}

int targetFromApi(const char* name)
{
    for (int i = 0; i < kTargetCount; ++i)
    {
        if (std::strcmp(name, kTargetApiNames[i]) == 0)
            return i;
    }
    return -1;
}

const char* sortLabel(Sort sort, bool ascending)
{
    // highest first, then lowest first
    switch (sort)
    {
    case Sort::Trending:
        return ascending ? tr("Least trending") : tr("Trending now");
    case Sort::Created:
        return ascending ? tr("Oldest first") : tr("Newest first");
    case Sort::Updated:
        return ascending ? tr("Least recently updated") : tr("Recently updated");
    case Sort::Downloads:
        return ascending ? tr("Least downloaded") : tr("Most downloaded");
    case Sort::Saves:
    case Sort::Count:
        break;
    }
    return ascending ? tr("Least saved") : tr("Most saved");
}

std::expected<Page, Error> fetchPage(const Query& query, const CancelToken& token)
{
    std::string variables = "{\"paginationArgs\":{\"page\":" + std::to_string(query.page) +
                            ",\"limit\":" + std::to_string(query.limit) + "},\"sort\":\"" +
                            kSortApiNames[static_cast<size_t>(query.sort)] + "\",\"order\":\"" + // i18n: English
                            (query.ascending ? "Asc" : "Desc") + "\",\"query\":" +
                            (query.search.empty() ? std::string("null") : escapeJson(query.search));
    const char* text = kPacksQuery;
    const char* field = "packs";
    if (query.kind == Kind::Themes)
    {
        text = kThemesQuery;
        field = "themes";
        variables += ",\"target\":";
        variables += query.target >= 0 && query.target < kTargetCount
                         ? "\"" + std::string(kTargetApiNames[query.target]) + "\""
                         : std::string("null");
        variables += ",\"isPartOfPack\":";
        variables += !query.inPack ? "null" : *query.inPack ? "true" : "false";
    }
    else if (query.kind == Kind::Splashes)
    {
        text = kSplashesQuery;
        field = "splashes";
    }
    variables += "}";

    auto root = request(text, variables, token);
    if (!root)
        return std::unexpected(root.error());
    const cJSON* list = get(get(get(root->get(), "data"), "switch"), field);
    const cJSON* info = get(list, "pageInfo");
    if (!cJSON_IsObject(list) || !cJSON_IsObject(info))
        return std::unexpected(wrongAnswer());

    Page page;
    page.page = number(info, "page");
    page.pageCount = number(info, "pageCount");
    page.itemCount = number(info, "itemCount");
    const cJSON* node = nullptr;
    cJSON_ArrayForEach(node, get(list, "nodes"))
    {
        if (query.kind == Kind::Packs)
            page.items.push_back(parsePack(node));
        else if (query.kind == Kind::Themes)
            page.items.push_back(parseTheme(node));
        else
            page.items.push_back(parseSplash(node));
    }
    return page;
}

std::expected<Item, Error> lookupId(const std::string& id, const CancelToken& token, std::optional<Kind> localKind)
{
    const std::string requested = localKind ? outdated::requestId(idLetter(*localKind), id) : id;
    auto root = request(kLookupQuery, "{\"id\":" + escapeJson(requested) + "}", token);
    // the API answers an ID it can't read with an error of its own
    if (!root && root.error().kind == themezer::ErrorKind::Api)
        return std::unexpected(trError("Nothing has the ID {}. Check it on themezer.net.", ErrorKind::NotFound,
                                       root.error().english + " " + root.error().detail, id));
    if (!root)
        return std::unexpected(root.error());
    const cJSON* found = get(get(get(root->get(), "data"), "switch"), "lookupById");
    if (!cJSON_IsObject(found))
        return std::unexpected(
            trError("Nothing has the ID {}. Check it on themezer.net.", ErrorKind::NotFound, {}, id));
    if (auto item = parseNode(found))
        return *item;
    const std::string type = string(found, "__typename");
    if (type == "SwitchRemoteInstallTheme" || type == "SwitchRemoteInstallSplash")
        return parseRemote(found, type == "SwitchRemoteInstallSplash");
    return std::unexpected(
        trError("This ID is for something the Switch app can't install.", ErrorKind::Unsupported, type));
}

std::expected<std::vector<Newer>, Error> checkUpdates(const std::vector<outdated::Query>& queries,
                                                      const CancelToken& token)
{
    if (token.cancelled())
        return std::unexpected(Error{{}, {}, ErrorKind::Cancelled});
    std::vector<Newer> newer;
    const std::vector<std::string> requests = outdated::fields(queries);
    for (size_t n = 0; n < requests.size(); ++n)
    {
        if (token.cancelled())
            return std::unexpected(Error{{}, {}, themezer::ErrorKind::Cancelled});
        const std::string query = "query CheckUpdates{switch{" + requests[n] + "}} " + kCheckUpdatesFragment;
        auto root = request(query.c_str(), "{}", token);
        if (!root)
            return std::unexpected(root.error());
        const cJSON* fields = get(get(root->get(), "data"), "switch");
        // field a<i> answers about queries[n * kBatch + i]
        for (size_t i = 0, at = n * outdated::kBatch; i < outdated::kBatch && at < queries.size(); ++i, ++at)
        {
            const cJSON* list = get(fields, ("a" + std::to_string(i)).c_str());
            if (!cJSON_IsArray(list))
                return std::unexpected(wrongAnswer());
            const cJSON* node = nullptr;
            cJSON_ArrayForEach(node, list)
            {
                if (auto item = parseNode(node))
                {
                    if (answers(queries[at].key, *item))
                        newer.push_back({queries[at].key, std::move(*item)});
                }
            }
        }
    }
    return newer;
}

namespace
{

// What went wrong with a download, when something did: a theme or splash comes as a file, JSON is the API saying what.
std::optional<Error> downloadError(const net::Response& response)
{
    if (response.curlCode != 0)
        return connectionError(response);
    if (response.ok() && response.contentType.find("json") == std::string::npos)
        return std::nullopt;
    Json root(cJSON_ParseWithLength(reinterpret_cast<const char*>(response.body.data()), response.body.size()));
    if (auto error = root ? apiError(root.get()) : std::nullopt)
    {
        log::error("API: %s (%s)", error->english.c_str(), error->detail.c_str());
        return std::move(*error);
    }
    return response.ok() ? wrongAnswer() : connectionError(response);
}

// A download into part, on the SD card as it comes, not in memory: a splash's few MB in one piece weren't always
// there in album mode.
std::expected<void, Error> fetchTo(const std::string& url, const std::string& part, const CancelToken& token,
                                   net::Progress* progress, bool exclusive = false)
{
    if (auto error = makeFolders(part))
        return std::unexpected(std::move(*error));
    unsigned before = fsResult();
    FILE* file = std::fopen(part.c_str(), exclusive ? "wbx" : "wb");
    if (!file)
        return std::unexpected(storageError(part, errno, "open", before)); // i18n: English
    before = fsResult();
    net::Response response = net::download(url, file, &token, progress);
    const bool closed = std::fclose(file) == 0;
    const int closeError = errno;
    if (response.fileFailed || (!closed && response.ok()))
    {
        auto error = storageError(part, response.fileFailed ? response.fileError : closeError,
                                  response.fileFailed ? "write" : "close", before); // i18n: English
        unlink(part.c_str()); // after: its own result mustn't stand for the write's
        return std::unexpected(std::move(error));
    }
    if (auto error = downloadError(response))
    {
        unlink(part.c_str());
        return std::unexpected(std::move(*error));
    }
    return {};
}

// A new download never has to put an existing file aside. When appending .part
// would exceed the SD budget, replace the extension for staging in the same folder.
std::string partFor(const std::string& path)
{
    return path.size() <= names::kMaxFinal ? path + ".part" : path.substr(0, path.rfind('.')) + ".part";
}

// A normalized or shortened name can already belong to another file, especially for remote
// installs without an ID. Leave even interrupted transfers alone. Only ENOENT means free.
std::expected<std::string, Error> destination(const std::string& folder, const names::File& file,
                                              const std::vector<std::string>& others, bool fresh = false)
{
    const auto known = [&](const std::string& path) {
        return std::any_of(others.begin(), others.end(), [&](const std::string& other) {
            return outdated::samePath(path, other);
        });
    };
    // A previous download can have a numbered name long after the collision
    // that caused it is gone. Match the complete generated path before trying
    // any new name under the stricter replacement budget.
    constexpr unsigned kMaxCopies = 99;
    std::string preferred;
    if (!fresh && !others.empty())
    {
        for (unsigned copy = 1; copy <= kMaxCopies; ++copy)
        {
            const auto saved = file.path(folder, copy, true);
            if (saved.empty())
                break;
            if (known(saved))
            {
                preferred = saved;
                break;
            }
        }
    }
    for (unsigned copy = 1; copy <= kMaxCopies; ++copy)
    {
        const auto path = preferred.empty() ? file.path(folder, copy, fresh) : preferred;
        if (path.empty())
            return std::unexpected(storageError(folder, ENAMETOOLONG));
        const bool replacing = known(path);
        bool taken = false;
        const std::string backup = updates::itemBackup(path);
        for (const std::string& candidate : {path, partFor(path), backup})
        {
            if (access(candidate.c_str(), F_OK) != 0)
            {
                if (errno == ENOENT)
                    continue;
                return std::unexpected(storageError(candidate));
            }
            if (candidate == path && replacing)
                continue;
            if (replacing)
                return std::unexpected(storageError(candidate, EEXIST));
            taken = true;
            break;
        }
        if (!taken)
            return path;
    }
    return std::unexpected(storageError(folder, EEXIST));
}

} // namespace

std::expected<void, Error> download(const std::string& url, const std::string& path, const CancelToken& token,
                                    net::Progress* progress)
{
    auto fetched = fetchTo(url, path + ".part", token, progress);
    if (!fetched)
        return std::unexpected(fetched.error());
    return updates::replace(path + ".part", path);
}

std::expected<std::string, Error> downloadInto(const std::string& url, const std::string& folder,
                                               const names::File& file, const CancelToken& token,
                                               net::Progress* progress)
{
    auto path = destination(folder, file, {}, true);
    if (!path)
        return path;
    const std::string part = partFor(*path);
    if (auto fetched = fetchTo(url, part, token, progress, true); !fetched)
        return std::unexpected(fetched.error());
    // A new download never replaces a file. Check again after the network wait.
    const bool exists = access(path->c_str(), F_OK) == 0;
    const int check = exists ? EEXIST : errno;
    const unsigned before = fsResult();
    if (check != ENOENT || rename(part.c_str(), path->c_str()) != 0)
    {
        auto error = storageError(*path, check != ENOENT ? check : errno, "rename", before); // i18n: English
        unlink(part.c_str());
        return std::unexpected(error);
    }
    return path;
}

std::expected<std::string, Error> placeUpdate(const std::string& staged, const std::string& folder,
                                              const names::File& file, const std::vector<std::string>& others,
                                              std::vector<std::string>& replaced)
{
    auto path = destination(folder, file, others);
    if (!path)
    {
        unlink(staged.c_str());
        return path;
    }
    if (auto error = makeFolders(*path))
    {
        unlink(staged.c_str());
        return std::unexpected(std::move(*error));
    }
    std::expected<void, Error> put;
    outdated::replace(staged, *path, others, replaced, [&put](const std::string& from, const std::string& to) {
        put = updates::replaceItem(from, to);
        return bool(put);
    });
    if (!put)
        return std::unexpected(put.error());
    return path;
}

std::string dateOf(const std::string& iso)
{
    return iso.substr(0, iso.find('T'));
}

} // namespace tz::themezer
