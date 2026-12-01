#include "sys/net.hpp"

#include "sys/log.hpp"
#include "core/certificates.hpp"
#include <curl/curl.h>
#ifndef TZ_DESKTOP
#include <mbedtls/base64.h>
#endif
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>
#include <switch.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <new>
#include <string_view>
#include <unordered_map>

namespace tz::net
{

namespace
{

constexpr long kConnectTimeout = 10;
constexpr long kLowSpeedLimit = 1;
constexpr long kLowSpeedTime = 30;

// A current list is strict. An abandoned build retries its first certificate failure once without checking,
// then uses that policy for every worker in the session, as Themezer-3DS does.
constexpr const char* kCaBundlePath = "romfs:/cacert.pem";
int64_t caBundleTime = -1;
std::atomic<bool> verificationOff{false};

#ifndef TZ_DESKTOP
// devkitPro's curl does TLS with libnx's ssl service, not mbedtls, and its SSL_CTX callback gets the connection's
// SslContext (taking it for an mbedtls_ssl_config wrote past curl's allocation). Measured on the console: the service
// trusts only the first certificate of an import (so curl's one-call CAINFO import trusts one root of the bundle),
// and all contexts share a pool of about 213 imported certificates, which curl reports as SSL connect error (35)
// when it runs out: never a verification failure, so it never turns verification off.
// A request tries the console's own roots first, then the bundle's other roots, one import each, in sets small
// enough that every worker can hold one at once; a connection that needed them closes after its request, and the
// set that worked is remembered for the host, and so is a host no set verified, which then skips them.
constexpr size_t kImportsPerConnection = 23;
std::vector<std::vector<u8>> caCerts; // the bundle's roots the console doesn't trust, DER; read-only after init
constexpr size_t kNoSet = SIZE_MAX, kNoneVerified = SIZE_MAX - 1;
std::mutex hostSetsMutex;
std::unordered_map<std::string, size_t> hostSets; // host -> the first index of the set that verified it, or kNoneVerified

struct CaSet
{
    size_t first, last;
};

CURLcode importCaSet(CURL*, void* context, void* set)
{
    const auto& [first, last] = *static_cast<const CaSet*>(set);
    for (size_t i = first; i < last; ++i)
        if (R_FAILED(sslContextImportServerPki(static_cast<SslContext*>(context), caCerts[i].data(),
                                               static_cast<u32>(caCerts[i].size()), SslCertificateFormat_Der, nullptr)))
            return CURLE_SSL_CONNECT_ERROR; // the pool ran out: a connection error, never a verification failure
    return CURLE_OK;
}

void useCaSet(CURL* easy, CaSet& set, size_t first)
{
    set = {first, first == kNoSet ? 0 : std::min(first + kImportsPerConnection, caCerts.size())};
    curl_easy_setopt(easy, CURLOPT_SSL_CTX_FUNCTION, first == kNoSet ? nullptr : importCaSet);
    curl_easy_setopt(easy, CURLOPT_SSL_CTX_DATA, &set);
    curl_easy_setopt(easy, CURLOPT_FORBID_REUSE, first == kNoSet ? 0L : 1L);
}

std::string hostOf(const std::string& url)
{
    const size_t start = url.find("://") == std::string::npos ? 0 : url.find("://") + 3;
    return url.substr(start, url.find_first_of(":/?#", start) - start);
}

// The bundle's PEM blocks, as DER, less the roots the console already trusts.
void loadCaCerts(const std::string& bundle)
{
    u32 all = static_cast<u32>(SslCaCertificateId_All), size = 0, total = 0;
    std::vector<u8> builtIns;
    if (R_SUCCEEDED(sslGetCertificateBufSize(&all, 1, &size)))
    {
        builtIns.resize(size);
        if (R_FAILED(sslGetCertificates(builtIns.data(), size, &all, 1, &total)))
            total = 0;
    }
    const auto* infos = reinterpret_cast<const SslBuiltInCertificateInfo*>(builtIns.data());
    caCerts.clear();
    // i18n: English
    constexpr std::string_view kBegin = "-----BEGIN CERTIFICATE-----", kEnd = "-----END CERTIFICATE-----";
    for (size_t begin = bundle.find(kBegin); begin != std::string::npos; begin = bundle.find(kBegin, begin + 1))
    {
        const size_t end = bundle.find(kEnd, begin);
        if (end == std::string::npos)
            break;
        std::string base64;
        for (size_t i = begin + kBegin.size(); i < end; ++i)
            if (!std::isspace(static_cast<unsigned char>(bundle[i])))
                base64 += bundle[i];
        std::vector<u8> der(base64.size());
        size_t length = 0;
        if (mbedtls_base64_decode(der.data(), der.size(), &length,
                                  reinterpret_cast<const unsigned char*>(base64.data()), base64.size()) != 0)
            continue;
        der.resize(length);
        const bool builtIn = std::any_of(infos, infos + total, [&der](const SslBuiltInCertificateInfo& info) {
            return info.status == SslTrustedCertStatus_EnabledTrusted && info.cert_size == der.size() &&
                   std::memcmp(info.cert_data, der.data(), der.size()) == 0;
        });
        if (!builtIn)
            caCerts.push_back(std::move(der));
    }
    log::info("CA bundle: %zu roots the console doesn't trust, of %u built in", caCerts.size(), total);
}
#endif

// Every socket curl opens and closes, by number: development builds only.
curl_socket_t openSocket(void*, curlsocktype, curl_sockaddr* address)
{
    const curl_socket_t fd = socket(address->family, address->socktype, address->protocol);
    log::info("net: socket %d opened", static_cast<int>(fd));
    return fd;
}

int closeSocket(void*, curl_socket_t fd)
{
    const int result = close(fd);
    log::info("net: socket %d closed: %d", static_cast<int>(fd), result);
    return result;
}

void setCertificates(CURL* easy, bool verify)
{
#ifdef TZ_DESKTOP
    // The desktop's host curl reads the bundle through the romfs: -> romfs symlink.
    curl_easy_setopt(easy, CURLOPT_CAINFO, verify ? kCaBundlePath : nullptr);
#else
    curl_easy_setopt(easy, CURLOPT_CAINFO, static_cast<char*>(nullptr));
#endif
    curl_easy_setopt(easy, CURLOPT_CAPATH, static_cast<char*>(nullptr));
}

CURLSH* share = nullptr;
// This thread's handle, kept between requests so its connection stays open for the next one. curl doesn't support
// sharing connections between threads, so each worker has its own and shares only DNS answers and TLS sessions.
thread_local CURL* threadEasy = nullptr;
Mutex shareLocks[CURL_LOCK_DATA_LAST];

void lock(CURL*, curl_lock_data data, curl_lock_access, void*)
{
    mutexLock(&shareLocks[data]);
}

void unlock(CURL*, curl_lock_data data, void*)
{
    mutexUnlock(&shareLocks[data]);
}

struct Transfer
{
    Response* response;
    const CancelToken* token;
    Progress* progress;
    CURL* easy = nullptr;
    FILE* file = nullptr; // a download's
    int toFile = -1;      // whether this answer's body goes to file: -1 until its first bytes
};

size_t write(char* data, size_t size, size_t count, void* user)
{
    auto* transfer = static_cast<Transfer*>(user);
    const size_t length = size * count;
    if (transfer->file && transfer->toFile < 0)
    {
        long status = 0;
        char* type = nullptr;
        curl_easy_getinfo(transfer->easy, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_getinfo(transfer->easy, CURLINFO_CONTENT_TYPE, &type);
        transfer->toFile = status >= 200 && status < 300 && !(type && std::strstr(type, "json"));
    }
    if (transfer->file && transfer->toFile)
    {
        if (std::fwrite(data, 1, length, transfer->file) != length)
        {
            transfer->response->fileFailed = true;
            return 0;
        }
        transfer->response->saved += length;
        return length;
    }
    try
    {
        transfer->response->body.insert(transfer->response->body.end(), data, data + length);
    }
    catch (const std::bad_alloc&)
    {
        transfer->response->outOfMemory = true;
        return 0; // exceptions must not cross curl's C callback
    }
    return length;
}

// The headers' lines: of each response a redirect goes through, the last one's Content-Disposition is kept.
size_t header(char* data, size_t size, size_t count, void* user)
{
    auto* transfer = static_cast<Transfer*>(user);
    const size_t length = size * count;
    std::string_view line(data, length);
    constexpr std::string_view kName = "content-disposition:";
    if (line.starts_with("HTTP/"))
    {
        transfer->response->contentDisposition.clear();
    }
    else if (line.size() > kName.size() && strncasecmp(line.data(), kName.data(), kName.size()) == 0)
    {
        line.remove_prefix(kName.size());
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t'))
            line.remove_prefix(1);
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' '))
            line.remove_suffix(1);
        transfer->response->contentDisposition = line;
    }
    return length;
}

int progressed(void* user, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t)
{
    auto* transfer = static_cast<Transfer*>(user);
    if (transfer->token && transfer->token->cancelled())
        return 1;
    if (transfer->progress)
    {
        transfer->progress->total.store(static_cast<uint64_t>(total > 0 ? total : 0));
        transfer->progress->received.store(static_cast<uint64_t>(now));
    }
    return 0;
}

} // namespace

bool init()
{
    if (curl_global_init(CURL_GLOBAL_ALL) != CURLE_OK)
        return false;
    verificationOff.store(false);
    std::string bundle;
    if (FILE* file = std::fopen(kCaBundlePath, "rb"))
    {
        char buffer[4096];
        for (size_t read; (read = std::fread(buffer, 1, sizeof(buffer), file)) > 0 && bundle.size() < 1024 * 1024;)
            bundle.append(buffer, read);
        std::fclose(file);
    }
    caBundleTime = certificates::bundleTime(bundle, __DATE__);
#ifdef TZ_DESKTOP
    if (const char* date = themezerDesktopCaDate())
        caBundleTime = certificates::bundleTime({}, date);
#else
    loadCaCerts(bundle); // curl_global_init started the ssl service
#endif
    for (Mutex& m : shareLocks)
        mutexInit(&m);
    share = curl_share_init();
    if (!share)
        return true;
    CURLSHcode res = CURLSHE_OK;
    res = static_cast<CURLSHcode>(res | curl_share_setopt(share, CURLSHOPT_LOCKFUNC, lock));
    res = static_cast<CURLSHcode>(res | curl_share_setopt(share, CURLSHOPT_UNLOCKFUNC, unlock));
    res = static_cast<CURLSHcode>(res | curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS));
    res = static_cast<CURLSHcode>(res | curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION));
    if (res != CURLSHE_OK)
    {
        log::warn("curl share setup failed: %d", res);
        curl_share_cleanup(share);
        share = nullptr;
    }
    return true;
}

void exit()
{
    if (share && curl_share_cleanup(share) == CURLSHE_OK)
        share = nullptr;
    curl_global_cleanup();
}

bool Response::cancelled() const
{
    return curlCode == CURLE_ABORTED_BY_CALLBACK;
}

bool Response::tls() const
{
    switch (curlCode)
    {
    case CURLE_PEER_FAILED_VERIFICATION: // also CURLE_SSL_CACERT
    case CURLE_SSL_CACERT_BADFILE:
    case CURLE_SSL_CERTPROBLEM:
    case CURLE_SSL_CRL_BADFILE:
    case CURLE_SSL_ISSUER_ERROR:
    case CURLE_SSL_PINNEDPUBKEYNOTMATCH:
    case CURLE_SSL_INVALIDCERTSTATUS:
        return true;
    default:
        return false;
    }
}

static Response request(const std::string& url, const CancelToken* token, Progress* progress, long timeoutSeconds,
                        const char* sentHeader, const std::string* body = nullptr, FILE* file = nullptr)
{
    Response response;
    if (!threadEasy)
        threadEasy = curl_easy_init();
    CURL* easy = threadEasy;
    if (!easy)
    {
        response.curlCode = CURLE_FAILED_INIT;
        return response;
    }
    // the last request's options point into its finished stack frame; its connection stays open
    curl_easy_reset(easy);
    char error[CURL_ERROR_SIZE] = "";
    Transfer transfer{&response, token, progress, easy, file};
    curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
    const bool verify = !verificationOff.load();
    curl_easy_setopt(easy, CURLOPT_SSL_VERIFYPEER, verify ? 1L : 0L);
    curl_easy_setopt(easy, CURLOPT_SSL_VERIFYHOST, verify ? 2L : 0L);
    setCertificates(easy, verify);
    curl_easy_setopt(easy, CURLOPT_USERAGENT, "themezer-nx/" APP_VERSION);
    curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, kConnectTimeout);
    curl_easy_setopt(easy, CURLOPT_LOW_SPEED_LIMIT, kLowSpeedLimit);
    curl_easy_setopt(easy, CURLOPT_LOW_SPEED_TIME, kLowSpeedTime);
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, timeoutSeconds);
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    if constexpr (std::string_view(APP_VERSION).contains("-dev"))
    {
        curl_easy_setopt(easy, CURLOPT_OPENSOCKETFUNCTION, openSocket);
        curl_easy_setopt(easy, CURLOPT_CLOSESOCKETFUNCTION, closeSocket);
    }
    curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, "");
    if (share)
        curl_easy_setopt(easy, CURLOPT_SHARE, share);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &transfer);
    curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, header);
    curl_easy_setopt(easy, CURLOPT_HEADERDATA, &transfer);
    curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, progressed);
    curl_easy_setopt(easy, CURLOPT_XFERINFODATA, &transfer);
    curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, error);
    curl_slist* headers = sentHeader ? curl_slist_append(nullptr, sentHeader) : nullptr;
    if (headers)
        curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers);

    if (body)
    {
        curl_easy_setopt(easy, CURLOPT_POST, 1L);
        curl_easy_setopt(easy, CURLOPT_POSTFIELDS, body->data());
        curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body->size()));
    }
    const auto performAgain = [&] {
        response = Response{};
        error[0] = '\0';
        if (file) // the last try's bytes go
        {
            std::fflush(file);
            ftruncate(fileno(file), 0);
            std::rewind(file);
            transfer.toFile = -1;
        }
        if (progress)
        {
            progress->received.store(0);
            progress->total.store(0);
        }
        response.curlCode = curl_easy_perform(easy);
    };
    bool retried = false;
    const auto started = std::chrono::steady_clock::now();
    int attempts = 1;
#ifndef TZ_DESKTOP
    const std::string host = hostOf(url);
    size_t first = kNoSet;
    bool noneVerified = false;
    if (verify)
    {
        std::lock_guard held(hostSetsMutex);
        if (auto it = hostSets.find(host); it != hostSets.end())
        {
            noneVerified = it->second == kNoneVerified;
            if (!noneVerified)
                first = it->second;
        }
    }
    CaSet set{};
    useCaSet(easy, set, first);
    response.curlCode = curl_easy_perform(easy);
    if (first != kNoSet && verify && response.tls())
    {
        first = kNoSet; // the remembered set no longer does: the console's own roots, then every set
        useCaSet(easy, set, first);
        performAgain();
        ++attempts;
    }
    for (size_t next = 0; verify && !noneVerified && response.tls() && next < caCerts.size();
         next += kImportsPerConnection)
    {
        first = next;
        useCaSet(easy, set, first);
        performAgain();
        ++attempts;
    }
    if (verify && (response.curlCode == CURLE_OK || (response.tls() && !noneVerified)))
    {
        std::lock_guard held(hostSetsMutex);
        if (response.curlCode != CURLE_OK)
            hostSets[host] = kNoneVerified; // every set failed: the next request tries the console's roots only
        else if (first == kNoSet)
            hostSets.erase(host);
        else
            hostSets[host] = first;
    }
    useCaSet(easy, set, kNoSet);
#else
    response.curlCode = curl_easy_perform(easy);
#endif
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    const bool clockBehind = certificates::clockBehind(caBundleTime, now);
    if (verify && response.tls() && (clockBehind || certificates::outdated(caBundleTime, now)))
    {
        retried = true;
        ++attempts;
        if (!verificationOff.exchange(true))
            log::warn(clockBehind ? "The console clock looks wrong (before the CA list's date): connecting without "
                                    "verifying from now on"
                                  : "The CA certificates are over three years old: connecting without verifying "
                                    "from now on");
        curl_easy_setopt(easy, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(easy, CURLOPT_SSL_VERIFYHOST, 0L);
        performAgain();
    }
    if (const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                              started).count();
        ms > 10000)
        log::info("Slow request: %s took %lld ms over %d attempts, curl %d", url.substr(0, url.find_first_of("?#")).c_str(),
                  static_cast<long long>(ms), attempts, response.curlCode);
    response.outOfMemory = response.outOfMemory || response.curlCode == CURLE_OUT_OF_MEMORY;
    if (response.outOfMemory)
        std::vector<uint8_t>().swap(response.body); // leave room to show the allocation failure
    curl_slist_free_all(headers); // the next request's reset lets go of the handle's pointer to it
    curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &response.status);
    char* type = nullptr;
    if (curl_easy_getinfo(easy, CURLINFO_CONTENT_TYPE, &type) == CURLE_OK && type)
        response.contentType = type;
    if (response.curlCode != CURLE_OK)
        response.error = error[0] ? error : curl_easy_strerror(static_cast<CURLcode>(response.curlCode));
    long connects = -1;
    curl_easy_getinfo(easy, CURLINFO_NUM_CONNECTS, &connects);
    const std::string safeUrl = url.substr(0, url.find_first_of("?#"));
    if (!progress && (!body || response.ok()))
        return response; // previews and API browsing need no per-request line in the report ring: a failed POST does
    log::info("%s %s: %d, HTTP %ld, %llu bytes, %ld new connections, verification %s",
              body ? "POST" : "GET", safeUrl.c_str(), response.curlCode, response.status,
              static_cast<unsigned long long>(response.body.size() + response.saved),
              connects, verify ? (retried ? "on, then off" : "on") : "off");
    return response;
}

Response get(const std::string& url, const CancelToken* token, Progress* progress, long timeoutSeconds,
             const char* sentHeader)
{
#ifdef TZ_DESKTOP
    if (themezerDesktopOffline(url.c_str()))
    {
        Response response;
        response.curlCode = CURLE_COULDNT_CONNECT;
        response.error = "Desktop offline test";
        return response;
    }
#endif
    return request(url, token, progress, timeoutSeconds, sentHeader);
}

Response download(const std::string& url, FILE* file, const CancelToken* token, Progress* progress)
{
#ifdef TZ_DESKTOP
    if (themezerDesktopOffline(url.c_str()))
    {
        Response response;
        response.curlCode = CURLE_COULDNT_CONNECT;
        response.error = "Desktop offline test";
        return response;
    }
#endif
    return request(url, token, progress, 0, nullptr, nullptr, file);
}

Response post(const std::string& url, const std::string& body, const char* contentType, const CancelToken* token,
              long timeoutSeconds)
{
    const std::string header = std::string("Content-Type: ") + contentType; // i18n: English
    return request(url, token, nullptr, timeoutSeconds, header.c_str(), &body);
}

void release()
{
    if (!threadEasy)
        return;
    curl_easy_reset(threadEasy); // nothing left pointing at a stack frame that's gone while it closes
    curl_easy_cleanup(threadEasy);
    threadEasy = nullptr;
}

} // namespace tz::net

#ifndef TZ_DESKTOP
#include <poll.h>

// curl waits with poll(NULL, 0, ms) while devkitPro's libnx TLS backend gives it no socket to watch during a
// handshake, and libnx's poll fails that at once (EFAULT): every worker spun on the ssl service through each
// handshake. Linked with --wrap=poll: such a wait sleeps, briefly, so the handshake still moves on quickly.
extern "C" int __real_poll(pollfd* fds, nfds_t count, int timeout);
extern "C" int __wrap_poll(pollfd* fds, nfds_t count, int timeout)
{
    if (count == 0)
    {
        svcSleepThread(static_cast<s64>(timeout < 0 || timeout > 10 ? 10 : timeout < 1 ? 1 : timeout) * 1000000);
        return 0;
    }
    return __real_poll(fds, count, timeout);
}
#endif
