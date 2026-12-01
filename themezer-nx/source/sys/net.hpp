// HTTP over curl. Each thread keeps its handle and so its connection between requests, and every handle shares DNS
// answers and TLS sessions, so a request to a host already talked to skips most of the connecting.

#pragma once

#include "sys/jobs.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace tz::net
{

bool init();
void exit();

// How much of a download is in, as it goes: total is 0 until its size is known.
struct Progress
{
    std::atomic<uint64_t> received{0};
    std::atomic<uint64_t> total{0};
};

struct Response
{
    bool outOfMemory = false;
    int curlCode = 0; // 0 when the request went through, whatever the status
    long status = 0;
    std::string contentType;
    std::string contentDisposition; // the last response's, after redirects; empty when it had none
    std::vector<uint8_t> body;
    uint64_t saved = 0;       // download: what went to the file, in place of body
    bool fileFailed = false;  // download: the file didn't take it
    int fileError = 0;        // and errno then
    std::string error; // curl's words for what went wrong

    bool ok() const { return curlCode == 0 && status >= 200 && status < 300; }
    bool cancelled() const;
    bool tls() const;
};

// A request on this thread's handle, which reuses its connection when it has one open to the host. sentHeader, when
// given, is sent with it ("Name: value"). Blocks: for the workers.
Response get(const std::string& url, const CancelToken* token = nullptr, Progress* progress = nullptr,
             long timeoutSeconds = 0, const char* sentHeader = nullptr);

// A POST of body, in the same way and on the same handle as get: the Themezer API's queries go in one, as no URL is long
// enough for what they ask, and the error report.
Response post(const std::string& url, const std::string& body, const char* contentType,
              const CancelToken* token = nullptr, long timeoutSeconds = 30);

// A GET as get makes, whose body goes to file as it comes when the answer is a success that isn't JSON: a download
// takes no memory of its size, which album mode's heap, its free memory in pieces, didn't always have. An error's
// body is kept in body, as get keeps it.
Response download(const std::string& url, FILE* file, const CancelToken* token = nullptr, Progress* progress = nullptr);

// Closes this thread's handle and its connections: for a worker on its way out, before the sockets go.
void release();

} // namespace tz::net
