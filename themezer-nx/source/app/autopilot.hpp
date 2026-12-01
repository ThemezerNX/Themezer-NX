// The autopilot drives the app from a script on the SD card (/Themes/ThemezerNX/autopilot.txt, see
// domain/autopilot_script.hpp), logs frame times and texture counts every 5 s, and writes a report
// (/Themes/ThemezerNX/autopilot-report.txt). Only in development builds: the Makefile defines TZ_DEVTOOLS for a version
// with "-dev", and without it these do nothing and no autopilot code is built.

#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace tz::autopilot
{

#ifdef TZ_DEVTOOLS
// Reads the script, when there is one.
void start();
// Once a frame, before input is read: moves the script on.
void frame();
// The buttons the script holds this frame.
uint64_t keys();
// The keyboard's answer from the script (type), when it has one: answer is then what to return.
bool answers(std::optional<std::string>& answer);
// The script has ended and the report is written.
bool quitting();
#else
inline void start() {}
inline void frame() {}
inline uint64_t keys()
{
    return 0;
}
inline bool answers(std::optional<std::string>&)
{
    return false;
}
inline bool quitting()
{
    return false;
}
#endif

} // namespace tz::autopilot
