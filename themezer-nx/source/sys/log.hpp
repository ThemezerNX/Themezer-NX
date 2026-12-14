#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace tz::log
{
class Ring
{
public:
    explicit Ring(size_t capacity = 200) : capacity_(capacity) {}

    void push(std::string line)
    {
        lines_.push_back(std::move(line));
        while (lines_.size() > capacity_)
            lines_.pop_front();
    }

    std::vector<std::string> tail() const { return {lines_.begin(), lines_.end()}; }

private:
    size_t capacity_;
    std::deque<std::string> lines_;
};

struct Memory
{
    uint64_t used = 0, available = 0; // bytes, at the time of collection
};
Memory memory();
void logMemory();

void setListener(void (*listener)());

void init();
void exit();
void info(const char* format, ...);
void warn(const char* format, ...);
void error(const char* format, ...);
std::vector<std::string> tail();
// The largest block the heap can give now, to 64 KB; 0 on the desktop. Its free memory can be in pieces too small
// for a picture's or a file's: for the log of a failure, not for every frame.
size_t largestBlock();
// Once a minute, from the main loop: the heap's free memory and its largest block, so a log shows whether the free
// memory comes apart over time.
void logHeap();
// Once, at the start: the heap the loader gave and the part of it used (see heap::largestClean), with what was locked.
void logHeapStart();
// How long the writer has been on its current batch of lines (SD card, then nxlink), 0 when idle.
int64_t writerBusyMs();
std::vector<std::string> tailNow(); // best effort for a fatal handler: never wait for a logger holding the mutex
} // namespace tz::log
