#ifdef TZ_DEVTOOLS

#include "domain/autopilot_script.hpp"

#include <switch.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <optional>
#include <utility>

namespace tz::autopilot
{

namespace
{

struct KeyName
{
    std::string_view name;
    uint64_t key;
};

constexpr KeyName kKeys[] = {
    {"A", HidNpadButton_A},         {"B", HidNpadButton_B},         {"X", HidNpadButton_X},
    {"Y", HidNpadButton_Y},         {"L", HidNpadButton_L},         {"R", HidNpadButton_R},
    {"ZL", HidNpadButton_ZL},       {"ZR", HidNpadButton_ZR},       {"PLUS", HidNpadButton_Plus},
    {"MINUS", HidNpadButton_Minus}, {"UP", HidNpadButton_Up},       {"DOWN", HidNpadButton_Down},
    {"LEFT", HidNpadButton_Left},   {"RIGHT", HidNpadButton_Right},
};

std::vector<std::string_view> words(std::string_view line)
{
    std::vector<std::string_view> out;
    size_t i = 0;
    while (i < line.size())
    {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i])))
            ++i;
        const size_t start = i;
        while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i])))
            ++i;
        if (i > start)
            out.push_back(line.substr(start, i - start));
    }
    return out;
}

std::optional<int> number(std::string_view text)
{
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc() || end != text.data() + text.size())
        return std::nullopt;
    return value;
}

std::optional<uint64_t> keys(std::string_view text)
{
    uint64_t result = 0;
    while (!text.empty())
    {
        const size_t plus = text.find('+');
        std::string name(text.substr(0, plus));
        for (char& c : name)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        bool known = false;
        for (const KeyName& key : kKeys)
        {
            if (key.name == name)
            {
                result |= key.key;
                known = true;
            }
        }
        if (!known)
            return std::nullopt;
        text = plus == std::string_view::npos ? std::string_view() : text.substr(plus + 1);
    }
    return result == 0 ? std::nullopt : std::optional<uint64_t>(result);
}

// What follows the command word, trimmed.
std::string rest(std::string_view line, std::string_view after)
{
    std::string_view text = line.substr(static_cast<size_t>(after.data() + after.size() - line.data()));
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    return std::string(text);
}

} // namespace

Script parse(std::string_view text)
{
    Script script;
    std::vector<std::pair<int, size_t>> repeats; // times, where the block's steps start
    int lineNumber = 0;
    for (size_t at = 0; at <= text.size();)
    {
        const size_t end = std::min(text.find('\n', at), text.size());
        ++lineNumber;
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        if (const size_t hash = line.find('#'); hash != std::string_view::npos)
            line = line.substr(0, hash);
        const auto w = words(line);
        if (w.empty())
            continue;
        const std::string_view command = w[0];
        auto& out = script.steps;
        bool ok = true;
        if (command == "wait" && w.size() == 2)
        {
            const auto frames = number(w[1]);
            ok = frames && *frames > 0;
            if (ok)
                out.push_back({Step::Kind::Wait, *frames});
        }
        else if (command == "press" && (w.size() == 2 || w.size() == 3))
        {
            const auto pressed = keys(w[1]);
            const auto frames = w.size() == 3 ? number(w[2]) : std::optional<int>(1);
            ok = pressed && frames && *frames > 0;
            if (ok)
            {
                out.push_back({Step::Kind::Hold, *frames, *pressed});
                out.push_back({Step::Kind::Wait, 1}); // let go, so the next press counts
            }
        }
        else if (command == "step" && w.size() >= 2)
            out.push_back({Step::Kind::Name, 0, 0, rest(line, w[0])});
        else if (command == "type" && w.size() >= 2)
            out.push_back({Step::Kind::Type, 0, 0, rest(line, w[0])});
        else if (command == "download" && w.size() == 2 &&
                 (w[1] == "packs" || w[1] == "themes" || w[1] == "splashes"))
            out.push_back({Step::Kind::Download, 0, 0, std::string(w[1])});
        else if (command == "shot" && w.size() == 2)
        {
            // a file name: nothing that leaves the shots folder
            ok = std::all_of(w[1].begin(), w[1].end(), [](char c) {
                return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_';
            });
            if (ok)
                out.push_back({Step::Kind::Shot, 0, 0, std::string(w[1])});
        }
        else if (command == "stats" && w.size() == 1)
            out.push_back({Step::Kind::Stats});
        else if (command == "quit" && w.size() == 1)
            out.push_back({Step::Kind::Quit});
        else if (command == "loop" && w.size() == 2)
        {
            const auto minutes = number(w[1]);
            ok = minutes && *minutes > 0;
            if (ok)
                script.minutes = *minutes;
        }
        else if (command == "repeat" && w.size() == 2)
        {
            const auto times = number(w[1]);
            ok = times && *times > 0;
            if (ok)
                repeats.emplace_back(*times, out.size());
        }
        else if (command == "end" && w.size() == 1 && !repeats.empty())
        {
            const auto [times, start] = repeats.back();
            repeats.pop_back();
            const std::vector<Step> block(out.begin() + static_cast<std::ptrdiff_t>(start), out.end());
            for (int i = 1; i < times; ++i)
                out.insert(out.end(), block.begin(), block.end());
        }
        else
            ok = false;
        if (!ok)
            script.errors.push_back("line " + std::to_string(lineNumber) + ": " + std::string(line));
    }
    if (!repeats.empty())
        script.errors.push_back(std::to_string(repeats.size()) + " repeat without an end");
    return script;
}

} // namespace tz::autopilot

#endif
