// The autopilot's script parser (built with TZ_DEVTOOLS, as development builds are).
#include "domain/autopilot_script.hpp"

#include <switch.h>

#include <cassert>
#include <cstdio>

using namespace tz::autopilot;

int main()
{
    {
        const Script script = parse("# a comment\n"
                                    "loop 30\n"
                                    "step scroll packs\n"
                                    "press down+R 90   # held, then let go\n"
                                    "wait 5\r\n"
                                    "type zelda breath\n"
                                    "type -\n"
                                    "download themes\n"
                                    "stats\n"
                                    "quit\n");
        assert(script.errors.empty());
        assert(script.minutes == 30);
        const auto& s = script.steps;
        assert(s.size() == 9);
        assert(s[0].kind == Step::Kind::Name && s[0].text == "scroll packs");
        assert(s[1].kind == Step::Kind::Hold && s[1].frames == 90 &&
               s[1].keys == (HidNpadButton_Down | HidNpadButton_R));
        assert(s[2].kind == Step::Kind::Wait && s[2].frames == 1); // the let-go after a press
        assert(s[3].kind == Step::Kind::Wait && s[3].frames == 5);  // \r and the comment don't count
        assert(s[4].kind == Step::Kind::Type && s[4].text == "zelda breath");
        assert(s[5].kind == Step::Kind::Type && s[5].text == "-");
        assert(s[6].kind == Step::Kind::Download && s[6].text == "themes");
        assert(s[7].kind == Step::Kind::Stats);
        assert(s[8].kind == Step::Kind::Quit);
    }
    {
        // a press defaults to one frame; repeat blocks nest and expand
        const Script script = parse("repeat 2\n press a\n repeat 3\n  press minus 2\n end\nend\n");
        assert(script.errors.empty());
        assert(script.steps.size() == 2 * (2 + 3 * 2));
        assert(script.steps[0].kind == Step::Kind::Hold && script.steps[0].frames == 1 &&
               script.steps[0].keys == HidNpadButton_A);
        assert(script.steps[2].keys == HidNpadButton_Minus && script.steps[2].frames == 2);
    }
    {
        // what isn't a command is reported by line, and left out
        const Script script = parse("press SOMETHING\nwait 0\nwait x\ndownload everything\nfly\nend\nrepeat 2\n");
        assert(script.steps.empty());
        assert(script.errors.size() == 7);
        assert(script.errors[0] == "line 1: press SOMETHING");
        assert(script.errors[4] == "line 5: fly");
        assert(script.errors[6] == "1 repeat without an end");
    }
    {
        // a shot's name is a file name, never a path
        const Script script = parse("shot themes-grid_1\nshot ../x\nshot a/b\n");
        assert(script.steps.size() == 1 && script.steps[0].kind == Step::Kind::Shot &&
               script.steps[0].text == "themes-grid_1");
        assert(script.errors.size() == 2);
    }
    assert(parse("").steps.empty() && parse("").errors.empty());
    std::puts("autopilot: commands, keys, comments, repeat blocks, loop, shots and bad lines passed");
}
