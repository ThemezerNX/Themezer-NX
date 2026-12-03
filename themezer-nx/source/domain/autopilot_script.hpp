// The autopilot's script (app/autopilot): lines of commands that press buttons and name the steps of a test run.
// Development builds only (TZ_DEVTOOLS, set by the Makefile for a version with "-dev").
//
//   wait <frames>                 nothing pressed
//   press <keys> [frames]         held, 1 frame by default, then let go for a frame; keys joined by +: A+B, DOWN
//   step <name>                   what follows is reported as name
//   type <text> / type -          the keyboard's next answer, or cancel: before the press that opens it; with none
//                                 queued the keyboard is cancelled
//   download packs|themes|splashes  the first item Themezer lists of that kind, into the autopilot's own folder; waits
//   stats                         logs the frame times and counts now
//   shot <name>                   once the pictures on screen are in, the screen as /switch/themezer-nx/shots/<name>.jpg
//                                 (letters, digits, - and _); waits
//                                 for the pictures only, not the page's data: wait for the page first
//   repeat <times> ... end        the lines between, that many times
//   loop <minutes>                start over at the end until that long has gone by
//   quit                          the report, then the app closes
// A # starts a comment.

#pragma once

#ifdef TZ_DEVTOOLS

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tz::autopilot
{

struct Step
{
    enum class Kind : uint8_t
    {
        Wait,
        Hold,
        Name,
        Type,
        Download,
        Stats,
        Shot,
        Quit,
    };
    Kind kind = Kind::Wait;
    int frames = 0; // 0 for the steps that take no time; a download or shot takes as long as it takes
    uint64_t keys = 0;
    std::string text;
};

struct Script
{
    std::vector<Step> steps;
    int minutes = 0; // loop: start over until then
    std::vector<std::string> errors; // "line 3: ..."
};

Script parse(std::string_view text);

} // namespace tz::autopilot

#endif
