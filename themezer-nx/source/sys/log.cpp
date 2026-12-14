#include "sys/log.hpp"

#include "sys/heap.hpp"
#include <switch.h>
#ifndef TZ_DESKTOP
#include <malloc.h>
#endif
#include <chrono>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iterator>
#include <mutex>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>

#ifndef TZ_DESKTOP
namespace
{
// What __libnx_initheap found, logged once the log runs. constinit: it runs before the constructors, which mustn't
// set these again.
constinit uintptr_t heapGivenStart = 0, heapGivenEnd = 0;
constinit tz::heap::Clean heapClean;
struct LockedPiece
{
    uintptr_t at;
    size_t size;
    u32 type, perm, attr;
};
constinit LockedPiece firstLocked[4]{};
constinit size_t firstLockedCount = 0;

// start: the walk before the heap is set up, where writable pages someone holds (transfer memory, a GPU mapping)
// can only be another program's and are left out too; later, those are this app's own
bool queryPiece(uintptr_t at, tz::heap::Piece& piece, bool start)
{
    MemoryInfo info{};
    u32 pageInfo = 0;
    if (R_FAILED(svcQueryMemory(&info, &pageInfo, at)))
        return false;
    constexpr u32 kHeld = MemAttr_IsBorrowed | MemAttr_IsIpcMapped | MemAttr_IsDeviceMapped;
    piece = {info.addr + info.size, info.perm == Perm_Rw && !(start && (info.attr & kHeld))};
    if (start && !piece.usable && firstLockedCount < std::size(firstLocked))
        firstLocked[firstLockedCount++] = {at, piece.end - at, info.type, info.perm, info.attr};
    return true;
}
} // namespace

extern "C" size_t __nx_heap_size;
extern "C" char* fake_heap_start; // newlib's sbrk hands out [fake_heap_start, fake_heap_end)
extern "C" char* fake_heap_end;

// libnx's own, but the heap is the largest part of what the loader gives that can be written: see heap::largestClean.
// Runs before malloc and the constructors.
extern "C" void __libnx_initheap(void)
{
    void* addr = nullptr;
    size_t size = 0;
    if (envHasHeapOverride())
    {
        addr = envGetHeapOverrideAddr();
        size = envGetHeapOverrideSize();
    }
    else
    {
        if (__nx_heap_size == 0)
        {
            u64 available = 0, used = 0;
            svcGetInfo(&available, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
            svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
            if (available > used + 0x200000)
                size = (available - used - 0x200000) & ~0x1FFFFF;
            if (size == 0)
                size = 0x2000000 * 16;
        }
        else
            size = __nx_heap_size;
        if (R_FAILED(svcSetHeapSize(&addr, size)))
            diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
    }
    heapGivenStart = reinterpret_cast<uintptr_t>(addr);
    heapGivenEnd = heapGivenStart + size;
    heapClean = tz::heap::largestClean(heapGivenStart, heapGivenEnd, [](uintptr_t at, tz::heap::Piece& piece) {
        return queryPiece(at, piece, true);
    });
    fake_heap_start = reinterpret_cast<char*>(heapClean.start);
    fake_heap_end = reinterpret_cast<char*>(heapClean.end);
}
#endif

namespace tz::log
{
namespace
{
std::mutex mutex;
std::condition_variable ready;
Ring ring;
std::deque<std::string> pending;
std::thread writer;
bool stopping = false;
std::atomic<void (*)()> listener{nullptr};
std::atomic<int64_t> batchStarted{0}; // when the writer began its current batch, steady ms; 0 when idle

int64_t steadyMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

void write(char level, const char* format, va_list args)
{
    char text[4096];
    vsnprintf(text, sizeof(text), format, args);
    std::string message(text);
    while (!message.empty() && message.back() == '\n')
        message.pop_back();
    auto now = std::chrono::system_clock::now();
    auto seconds = std::chrono::system_clock::to_time_t(now);
    tm local{};
    localtime_r(&seconds, &local);
    char prefix[40];
    snprintf(prefix, sizeof(prefix), "%02d:%02d:%02d.%03d %c ", local.tm_hour, local.tm_min, local.tm_sec,
             int(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000), level);
    std::lock_guard lock(mutex);
    size_t start = 0;
    do
    {
        auto end = message.find('\n', start);
        std::string line = prefix + message.substr(start, end - start);
        ring.push(line);
        // nxlink's stdout is a socket that can stall: the writer prints it, never a caller holding this mutex
        if (!writer.joinable())
            std::puts(line.c_str());
        if (pending.size() < 200)
            pending.push_back(std::move(line));
        if (end == std::string::npos)
            break;
        start = end + 1;
    } while (start < message.size());
    ready.notify_one();
    if (auto notify = listener.load()) notify();
}
} // namespace

void setListener(void (*notify)())
{
    listener = notify;
}

Memory memory()
{
    u64 used = 0, total = 0;
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    return {used, total >= used ? total - used : 0};
}

void logMemory()
{
    const auto now = memory();
    info("memory: %llu bytes used, %llu bytes available", static_cast<unsigned long long>(now.used),
         static_cast<unsigned long long>(now.available));
}

void init()
{
    // SD writes can stall or fail; keep them off the UI and network workers.
    writer = std::thread([] {
        mkdir("/Themes", 0777);
        mkdir("/Themes/ThemezerNX", 0777);
        unlink("/Themes/ThemezerNX/log.old.txt");
        rename("/Themes/ThemezerNX/log.txt", "/Themes/ThemezerNX/log.old.txt");
        FILE* file = std::fopen("/Themes/ThemezerNX/log.txt", "wb");
        size_t bytes = 0;
        for (;;)
        {
            std::unique_lock lock(mutex);
            ready.wait(lock, [] { return stopping || !pending.empty(); });
            if (pending.empty() && stopping)
                break;
            auto lines = std::move(pending);
            pending.clear();
            lock.unlock();
            batchStarted = steadyMs();
            for (const auto& line : lines)
            {
                if (file && bytes + line.size() + 1 > 512 * 1024 - 80)
                {
                    std::fprintf(file, "%.12s W Log file limit reached; continuing in memory.\n", line.c_str());
                    std::fclose(file);
                    file = nullptr;
                }
                else if (file)
                {
                    if (std::fprintf(file, "%s\n", line.c_str()) < 0 || std::fflush(file) != 0)
                    {
                        std::fclose(file);
                        file = nullptr;
                    }
                    bytes += line.size() + 1;
                }
                // after the SD card's copy; nxlink's socket is non-blocking, so a line it can't take is dropped
                if (std::puts(line.c_str()) < 0)
                    std::clearerr(stdout);
            }
            batchStarted = 0;
        }
        if (file)
            std::fclose(file);
    });
}

void exit()
{
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    ready.notify_one();
    if (writer.joinable())
        writer.join();
}

void info(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    write('I', format, args);
    va_end(args);
}

void warn(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    write('W', format, args);
    va_end(args);
}

void error(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    write('E', format, args);
    va_end(args);
}

std::vector<std::string> tail()
{
    std::lock_guard lock(mutex);
    return ring.tail();
}
size_t largestBlock()
{
#ifdef TZ_DESKTOP
    return 0;
#else
    size_t low = 0, high = size_t{256} << 20;
    while (high - low > 64 * 1024)
    {
        const size_t middle = low + (high - low) / 2;
        // volatile: a malloc freed straight away, unused, is one the compiler may leave out, and the answer was then
        // always the ceiling
        void* volatile block = std::malloc(middle);
        if (block)
        {
            std::free(block);
            low = middle;
        }
        else
            high = middle;
    }
    return low;
#endif
}

void logHeap()
{
#ifndef TZ_DESKTOP
    const struct mallinfo heap = mallinfo();
    // pages of the heap so far that can't be written: this app's thread stacks and transfer memory, a steady few
    const auto locked =
        heap::largestClean(reinterpret_cast<uintptr_t>(fake_heap_start), reinterpret_cast<uintptr_t>(sbrk(0)),
                           [](uintptr_t at, heap::Piece& piece) { return queryPiece(at, piece, false); });
    info("Heap: %zu KB free of %zu KB, the largest block %zu KB; %zu KB locked in %zu pieces%s",
         static_cast<size_t>(heap.fordblks) / 1024, static_cast<size_t>(heap.arena) / 1024, largestBlock() / 1024,
         locked.lockedBytes / 1024, locked.lockedPieces, locked.known ? "" : " (the kernel didn't say)");
#endif
}

void logHeapStart()
{
#ifndef TZ_DESKTOP
    info("Heap: %zu MB from 0x%lx; %zu MB at 0x%lx used, %zu KB in %zu locked pieces left out%s",
         (heapGivenEnd - heapGivenStart) >> 20, static_cast<unsigned long>(heapGivenStart),
         (heapClean.end - heapClean.start) >> 20, static_cast<unsigned long>(heapClean.start),
         heapClean.lockedBytes / 1024, heapClean.lockedPieces,
         heapClean.known ? "" : " (the kernel didn't say what can be written: all of it used)");
    for (size_t i = 0; i < firstLockedCount; ++i)
        info("Heap: locked at 0x%lx, %zu KB, type 0x%x, permission %u, attribute 0x%x",
             static_cast<unsigned long>(firstLocked[i].at), firstLocked[i].size / 1024, firstLocked[i].type,
             firstLocked[i].perm, firstLocked[i].attr);
#endif
}

int64_t writerBusyMs()
{
    const int64_t started = batchStarted.load();
    return started ? steadyMs() - started : 0;
}

std::vector<std::string> tailNow()
{
    std::unique_lock lock(mutex, std::try_to_lock);
    return lock.owns_lock() ? ring.tail() : std::vector<std::string>{};
}
} // namespace tz::log
