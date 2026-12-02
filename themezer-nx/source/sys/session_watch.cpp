#include "sys/session.hpp"

#include "sys/files.hpp"
#include "sys/log.hpp"
#include "services/updates.hpp"
#include <switch.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <dirent.h>
#include <mutex>
#include <string_view>
#include <thread>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

namespace tz::session
{
namespace
{
constexpr const char* kPath = "/Themes/ThemezerNX/session.txt";
constexpr const char* kLast = "/Themes/ThemezerNX/last-session.txt";
constexpr const char* kCrashes = "/atmosphere/crash_reports";
Snapshot base;
std::atomic<uint64_t> lastFrame{0};
std::atomic<bool> foreground{true}, stopping{false}, active{false};
std::atomic<int> held{0};
// A new log line: written within kWriteEveryMs. A focus change (urgent) is written at once.
std::atomic<bool> dirty{true}, urgent{false};
// Each write is a file and four or five FAT directory updates next to the player's downloads: not more often.
constexpr uint64_t kWriteEveryMs = 2000;
// Where the main loop is, for a freeze: the journal names the phase it stopped in.
std::atomic<const char*> mainPhase{"start"};
std::atomic<uint64_t> phaseSince{0};
std::vector<std::string> lastLog; // the last log tail read, under writeMutex
std::mutex writeMutex, wakeMutex;
std::condition_variable wake;
Thread writer, watchdog;
std::atomic<bool> exitRequested{false};
bool watching = false;
bool started = false, available = true, exitLocked = false;
AppletHookCookie hook;

uint64_t nowMs()
{
#ifdef TZ_DESKTOP
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#else
    return armTicksToNs(armGetSystemTick()) / 1000000; // independent of clock corrections and time-service availability
#endif
}

std::optional<std::string> read(const std::string& path, size_t limit = 1024 * 1024)
{
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return std::nullopt;
    std::string text;
    char block[4096];
    size_t count;
    while ((count = std::fread(block, 1, sizeof(block), file)) != 0 && text.size() + count <= limit)
        text.append(block, count);
    const bool valid = std::feof(file) && !std::ferror(file);
    std::fclose(file);
    return valid ? std::optional<std::string>(std::move(text)) : std::nullopt;
}

void removeJournal()
{
    unlink(kPath);
    unlink((std::string(kPath) + ".old").c_str());
    unlink((std::string(kPath) + ".part").c_str());
}

std::atomic<uint64_t> snapshotStarted{0}; // nowMs() when the current snapshot began, 0 between them

struct Busy
{
    Busy() { snapshotStarted = nowMs(); }
    ~Busy() { snapshotStarted = 0; }
};

void snapshot()
{
    std::lock_guard lock(writeMutex);
    if (!active)
        return;
    const Busy busy;
    Snapshot next = base;
    const auto memory = log::memory();
    next.report.memoryUsed = memory.used;
    next.report.memoryAvailable = memory.available;
    // never wait for the log's mutex: a logger stuck mid-line must not stop the journal that records the stall
    if (auto tail = log::tailNow(); !tail.empty())
        lastLog = std::move(tail);
    next.report.log = lastLog;
    next.foreground = foreground;
    const auto last = lastFrame.load();
    const auto now = nowMs();
    next.stalledMs = foreground && held == 0 && last && now >= last ? now - last : 0;
    if (next.stalledMs >= 1000)
    {
        char line[120];
        std::snprintf(line, sizeof(line), "--:--:--.--- W watch: the main loop has been in %s for %llu ms",
                      mainPhase.load(), static_cast<unsigned long long>(now - phaseSince.load()));
        if (next.report.log.size() >= 200) // parse() takes at most 200 lines
            next.report.log.erase(next.report.log.begin());
        next.report.log.emplace_back(line);
    }
    const std::string text = toText(next);
    // The writer is the sole owner of this path, including its sibling temporary and backup.
    (void)files::write(kPath, {reinterpret_cast<const uint8_t*>(text.data()), text.size()});
}

void onApplet(AppletHookType type, void*)
{
    if (type == AppletHookType_OnFocusState)
    {
        foreground = appletGetFocusState() == AppletFocusState_InFocus;
        lastFrame = nowMs();
        urgent = true;
        wake.notify_one();
    }
    else if (type == AppletHookType_OnResume)
        lastFrame = nowMs();
    else if (type == AppletHookType_OnExitRequest)
    {
        // A normal HOME close/restart request is not a crash, even if later cleanup times out.
        active = false;
        exitRequested = true;
        std::lock_guard lock(writeMutex);
        removeJournal();
    }
}

void changed()
{
    dirty = true;
}

void run(void*)
{
    uint64_t previous = nowMs(), nextWrite = 0;
    bool wasStalled = false;
    while (!stopping)
    {
        const auto now = nowMs();
        // The whole process may have been suspended by HOME/sleep. That gap is not a foreground freeze.
        if (now - previous > 2000)
            lastFrame = now;
        previous = now;
        try
        {
            // while the main loop is stalled, every time, so the journal says for how long
            const auto last = lastFrame.load();
            const bool stalled = foreground && held == 0 && last && now >= last && now - last >= 1000;
            // and once when a stall ends, or the journal would say stalled until the next log line
            if (urgent.exchange(false) || (now >= nextWrite && (dirty || stalled || wasStalled)))
            {
                dirty = false;
                wasStalled = stalled;
                snapshot();
                nextWrite = now + kWriteEveryMs;
            }
        }
        catch (...)
        {
            active = false; // diagnostics must not bring down the app if the heap or SD card fails
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::unique_lock lock(wakeMutex);
        wake.wait_for(lock, std::chrono::milliseconds(250));
    }
}

// A freeze that only a reboot ends becomes a crash report naming where every thread waits. This thread touches no
// lock, file or socket, so whatever holds up the main loop (and the journal's writer) can't hold it up too.
void watch(void*)
{
    constexpr uint64_t kFrozenMs = 20000, kStuckMs = 30000;
    uint64_t previous = nowMs();
    while (!stopping)
    {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const auto now = nowMs(), last = lastFrame.load();
        if (now - previous > 3000) // the console slept: the gap is not a freeze
            lastFrame = now;
        else
        {
            // the main loop stalled, or the journal's or the log's writer is stuck mid-write (a freeze has stopped
            // both writers before any stall the journal could record)
            const auto snapshotAt = snapshotStarted.load();
            const bool frozen = foreground && held == 0 && !exitRequested && last && now > last && now - last > kFrozenMs;
            const bool writerStuck = (snapshotAt && now > snapshotAt && now - snapshotAt > kStuckMs) ||
                                     log::writerBusyMs() > static_cast<int64_t>(kStuckMs);
            if (frozen || writerStuck)
            {
#ifndef TZ_DESKTOP
                // a deliberate data abort: Atmosphere's crash report lists every thread's registers and stack
                *static_cast<volatile uint64_t*>(nullptr) = now - last;
#endif
            }
        }
        previous = now;
    }
}
}

std::optional<report::Report> takeLastSession()
{
    std::string source = kPath;
    auto text = read(source);
    if (!text)
    {
        source += ".old"; // a power cut between the two FAT renames leaves the previous complete snapshot here
        text = read(source);
    }
    if (!text)
        return std::nullopt;
    // Consume before asking: a crash in the prompt must not ask for the same session twice.
    if (!updates::replace(source, kLast))
    {
        available = false; // don't overwrite evidence that could not be archived
        log::warn("Couldn't keep the previous session; session tracking is disabled for this run");
        return std::nullopt;
    }
    removeJournal();
    auto previous = parse(*text);
    if (!previous)
        return std::nullopt;
    std::optional<Crash> matching;
    if (DIR* directory = opendir(kCrashes))
    {
        while (dirent* entry = readdir(directory))
        {
            const std::string name = entry->d_name;
            if (auto header = crashReport(name, "Atmosphère Crash Report"); header &&
                previous->started != 0 && previous->programId != 0 && header->programId == previous->programId &&
                header->timestamp >= previous->started && (!matching || header->timestamp > matching->timestamp))
            {
                if (auto body = read(std::string(kCrashes) + "/" + name, 256 * 1024))
                    if (auto decoded = crashReport(name, *body))
                        matching = std::move(decoded);
            }
        }
        closedir(directory);
    }
    const auto how = ending(*previous, matching);
#ifndef TZ_DESKTOP
    // A missing exit marker alone cannot distinguish forced termination or power loss. Don't blame the app for it.
    if (how.kind == "unclean exit")
    {
        log::info("Previous session had no crash, freeze or fatal evidence; not asking after a possible power off");
        return std::nullopt;
    }
#endif
    log::warn("Previous session: %s (%s)", how.kind.c_str(), how.detail.c_str());
    auto report = std::move(previous->report);
    report.kindText = how.kind;
    report.message = how.kind == "crash"         ? "Themezer-NX crashed"
                     : how.kind == "freeze"      ? "Themezer-NX froze"
                     : how.kind == "fatal error" ? "Themezer-NX stopped on an error"
                                                 : "Themezer-NX closed unexpectedly";
    report.detail = how.detail;
    return report;
}

void begin()
{
    if (!available)
        return;
    base = Snapshot{};
    base.report.version = APP_VERSION;
    const auto type = appletGetAppletType();
    base.report.launch = type == AppletType_Application || type == AppletType_SystemApplication ? "application" : "applet";
    svcGetInfo(&base.programId, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
#ifdef TZ_DESKTOP
    base.started = std::time(nullptr);
#else
    // creport uses LocalSystemClock, which need not be the clock cached by newlib's time().
    if (R_SUCCEEDED(timeInitialize()))
    {
        timeGetCurrentTime(TimeType_LocalSystemClock, &base.started);
        timeExit();
    }
#endif
    lastFrame = nowMs();
    foreground = appletGetFocusState() == AppletFocusState_InFocus;
    stopping = false;
    active = true;
    snapshot();
    // Higher priority than the main loop: a CPU spin on an applet's single core must not starve the journal.
    if (R_FAILED(threadCreate(&writer, run, nullptr, nullptr, 0x20000, 0x2b, -2)))
    {
        active = false;
        removeJournal();
        log::warn("Couldn't start the session writer");
        return;
    }
    if (R_FAILED(threadStart(&writer)))
    {
        threadClose(&writer);
        active = false;
        removeJournal();
        log::warn("Couldn't start the session writer");
        return;
    }
    started = true;
    exitRequested = false;
    // Above the writer: it must run while every other thread of the app waits. A development build (version with
    // "-dev") only: a release never faults on purpose.
    if constexpr (std::string_view(APP_VERSION).contains("-dev"))
    {
        // the highest priority the process may use, on a core other than the main loop's when it may use one
        int priority = 0x2a, core = -2;
#ifndef TZ_DESKTOP
        u64 cores = 0, priorities = 0;
        if (R_SUCCEEDED(svcGetInfo(&priorities, InfoType_PriorityMask, CUR_PROCESS_HANDLE, 0)) && priorities)
            priority = __builtin_ctzll(priorities);
        const u32 mainCore = svcGetCurrentProcessorNumber();
        if (R_SUCCEEDED(svcGetInfo(&cores, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)))
            for (int i = 0; i < 4 && core < 0; ++i)
                if ((cores >> i & 1) && static_cast<u32>(i) != mainCore)
                    core = i;
#endif
        const Result created = threadCreate(&watchdog, watch, nullptr, nullptr, 0x4000, priority, core);
        watching = R_SUCCEEDED(created);
        if (watching && R_FAILED(threadStart(&watchdog)))
        {
            threadClose(&watchdog);
            watching = false;
        }
        if (watching)
            log::info("Watchdog: priority 0x%x, core %d", priority, core);
        else
            log::warn("Watchdog: not started (0x%x), priority 0x%x, core %d", created, priority, core);
    }
    exitLocked = R_SUCCEEDED(appletLockExit());
    appletHook(&hook, onApplet, nullptr);
    log::setListener(changed);
}

void frame() { lastFrame = nowMs(); }

void phase(const char* name)
{
    mainPhase = name;
    phaseSince = nowMs();
}

const char* currentPhase()
{
    return mainPhase.load();
}

bool watchdogRunning()
{
    return watching;
}

void holdWatch(bool hold)
{
    held += hold ? 1 : -1;
    lastFrame = nowMs();
}

void saveNow() { snapshot(); }

void saveFatal(const char* why) noexcept
{
    try
    {
        // terminate may have been called by the writer itself, or while a logger owns its mutex.
        std::unique_lock lock(writeMutex, std::try_to_lock);
        if (!lock.owns_lock() || !active)
            return;
        active = false; // the periodic writer must not overwrite the fatal marker before abort
        Snapshot next = base;
        const auto memory = log::memory();
        next.report.memoryUsed = memory.used;
        next.report.memoryAvailable = memory.available;
        next.report.log = log::tailNow();
        if (next.report.log.size() == 200)
            next.report.log.erase(next.report.log.begin());
        char clock[16] = "00:00:00";
        const auto now = std::time(nullptr);
        std::tm local{};
        if (localtime_r(&now, &local))
            std::strftime(clock, sizeof(clock), "%H:%M:%S", &local);
        char line[256];
        // the largest block says whether the heap was in pieces: an out-of-memory end with plenty available
        std::snprintf(line, sizeof(line),
                      "%s.000 E the app stopped on a fatal error: %s (%llu used, %llu available, largest block %zu KB)",
                      clock, why ? why : "", static_cast<unsigned long long>(memory.used),
                      static_cast<unsigned long long>(memory.available), log::largestBlock() / 1024);
        next.report.log.emplace_back(line);
        const auto text = toText(next);
        (void)files::write(kPath, {reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    }
    catch (...) {} // an exhausted heap must still reach abort and Atmosphere's crash reporter
}

void end()
{
    if (!started)
        return;
    log::setListener(nullptr);
    stopping = true;
    wake.notify_one();
    threadWaitForExit(&writer);
    threadClose(&writer);
    if (watching)
    {
        threadWaitForExit(&watchdog);
        threadClose(&watchdog);
        watching = false;
    }
    appletUnhook(&hook);
    active = false;
    removeJournal();
    started = false;
    if (exitLocked)
        appletUnlockExit();
    exitLocked = false;
}

#ifdef TZ_DESKTOP
void simulate(const std::string& kind)
{
    log::info("desktop: simulated %s", kind.c_str());
    if (kind == "freeze")
    {
        // Stop the real heartbeat and let the independent writer observe a foreground stall.
        std::this_thread::sleep_for(std::chrono::seconds(11));
        std::_Exit(0); // only the independent writer can have recorded the freeze
    }
    saveNow();
    if (kind == "crash")
    {
        mkdir("/atmosphere", 0777);
        mkdir(kCrashes, 0777);
        char name[96];
        std::snprintf(name, sizeof(name), "%s/%011llu_%016llx.log", kCrashes,
                      static_cast<unsigned long long>(std::time(nullptr)), static_cast<unsigned long long>(base.programId));
        const std::string crash = "Atmosphère Crash Report (v1.7):\nException Info:\n    Type: Data Abort\n"
                                  "    Fault Address: 0x000000000000000c\nCrashed Thread Info:\n"
                                  "    PC: 0x12345678 (themezer-nx + 0x1234)\n    LR: 0x12345000 (themezer-nx + 0xabc)\n"
                                  "    SP: 0x70000000\n";
        (void)files::write(name, {reinterpret_cast<const uint8_t*>(crash.data()), crash.size()});
    }
    std::_Exit(0); // no destructors and no clean-session removal, as with a killed process
}
#endif
}
