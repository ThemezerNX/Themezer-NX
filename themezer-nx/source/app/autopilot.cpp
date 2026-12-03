#ifdef TZ_DEVTOOLS

#include "app/autopilot.hpp"

#include "domain/autopilot_script.hpp"
#include "gfx/text.hpp"
#include "gfx/texture.hpp"
#include "scenes/images.hpp"
#include "services/themezer.hpp"
#include "sys/files.hpp"
#include "sys/jobs.hpp"
#include "sys/log.hpp"
#include "sys/session.hpp"

#include <switch.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <malloc.h>
#include <map>
#include <memory>
#include <new>
#include <utility>
#include <sys/stat.h>

namespace tz::autopilot
{

// its downloads, like all the app's, are asked for as themezer-nx/<APP_VERSION>: Themezer doesn't count a -dev one
static_assert(std::string_view(APP_VERSION).contains("-dev"), "the autopilot is for development builds only");

namespace
{

constexpr const char* kScriptPath = "/Themes/ThemezerNX/autopilot.txt";
constexpr const char* kReportPath = "/Themes/ThemezerNX/autopilot-report.txt";
// outside /Themes, so the library never lists what it downloads and no file of the user's is touched
constexpr const char* kDownloadFolder = "/switch/.themezer-nx-autopilot";
constexpr const char* kShotFolder = "/switch/themezer-nx/shots";
constexpr int kShotSettleFrames = 60; // no picture coming for this long: the last ones have faded in
constexpr int kShotMaxFrames = 60 * 30;
constexpr double kStatsSeconds = 5;
constexpr double kStallMs = 1000; // a frame this long fails its step
constexpr double kAsleepMs = 3000; // one longer is the console asleep

struct Outcome
{
    int runs = 0;
    int failed = 0;
    double worstMs = 0;
    std::string lastFailure;
};

Script script;
size_t current = 0;
int stepFrame = 0; // frames into the current step
bool running = false;
bool quit = false;
uint64_t held = 0;
std::vector<std::optional<std::string>> typed;

u64 startTick = 0, lastTick = 0, windowTick = 0;
int loops = 1;
// the step being run: its name, and what it had seen when it began
std::string stepName = "start";
size_t stepTextures = 0, stepPictures = 0;
double stepWorstMs = 0;
std::string stepFailure;
std::map<std::string, Outcome> outcomes;
std::vector<std::string> order; // steps in the order they first ran

// this window of kStatsSeconds, and the whole run
int windowFrames = 0;
double windowMs = 0, windowWorstMs = 0;
double worstMs = 0;
std::string worstStep;
size_t peakPictures = 0, peakBytes = 0, peakLines = 0;

// a download: 0 none, 1 under way, 2 done, 3 failed (set on the main thread, from the job's post)
int downloading = 0;
std::string downloadError;

// a shot: frames waited, and of them the last in a row with no picture coming
int shotFrames = 0, shotSettled = 0;

// A step's failures, each said once: one download's doesn't hide another's.
void failStep(const std::string& why)
{
    stepFailure += (stepFailure.empty() ? "" : "; ") + why;
}

// The screen as kShotFolder/<name>.jpg, through caps:sc (hbloader may use any service; no debug mode on 10.0.0+).
void takeShot(const std::string& name)
{
    // a fragmented heap may not have it: the step fails and the script goes on
    constexpr size_t kJpegBytes = 0x80000;
    const std::unique_ptr<uint8_t[]> jpeg(new (std::nothrow) uint8_t[kJpegBytes]);
    if (!jpeg)
    {
        failStep("shot " + name + ": no memory");
        return;
    }
    u64 size = 0;
    Result rc = capsscInitialize();
    if (R_SUCCEEDED(rc))
    {
        rc = capsscCaptureJpegScreenShot(&size, jpeg.get(), kJpegBytes, ViLayerStack_Default, 1'000'000'000);
        capsscExit();
    }
    if (R_FAILED(rc))
    {
        char code[16];
        std::snprintf(code, sizeof(code), "0x%x", rc);
        failStep("shot " + name + ": caps:sc " + code);
        return;
    }
    mkdir("/switch/themezer-nx", 0777);
    mkdir(kShotFolder, 0777);
    const std::string path = std::string(kShotFolder) + "/" + name + ".jpg";
    if (auto saved = files::write(path, {jpeg.get(), size}); !saved)
        failStep("shot " + name + ": " + saved.error().english);
    else
        log::info("autopilot: shot %s, %llu bytes", path.c_str(), static_cast<unsigned long long>(size));
}

double secondsSince(u64 tick)
{
    return static_cast<double>(armTicksToNs(armGetSystemTick() - tick)) / 1e9;
}

void endStep()
{
    if (stepName.empty())
        return;
    const auto textures = gfx::textureStats().failures, pictures = scenes::images().failures();
    if (textures > stepTextures)
        failStep(std::to_string(textures - stepTextures) + " textures not made");
    if (pictures > stepPictures)
        failStep(std::to_string(pictures - stepPictures) + " pictures not loaded");
    if (stepWorstMs >= kStallMs)
        failStep("a frame of " + std::to_string(static_cast<int>(stepWorstMs)) + " ms");
    auto [it, added] = outcomes.try_emplace(stepName);
    if (added)
        order.push_back(stepName);
    Outcome& outcome = it->second;
    ++outcome.runs;
    outcome.worstMs = std::max(outcome.worstMs, stepWorstMs);
    if (!stepFailure.empty())
    {
        ++outcome.failed;
        outcome.lastFailure = stepFailure;
        log::warn("autopilot: step %s failed: %s", stepName.c_str(), stepFailure.c_str());
    }
}

void beginStep(std::string name)
{
    endStep();
    stepName = std::move(name);
    stepTextures = gfx::textureStats().failures;
    stepPictures = scenes::images().failures();
    stepWorstMs = 0;
    stepFailure.clear();
}

void writeReport(bool finished)
{
    std::string text = "Themezer-NX autopilot report\nversion " APP_VERSION "\n";
    char line[512];
    std::snprintf(line, sizeof(line), "status: %s after %.1f minutes, loop %d\n",
                  finished ? "finished" : "running (a stall watchdog trip or a crash stops it here)",
                  secondsSince(startTick) / 60, loops);
    text += line;
    std::snprintf(line, sizeof(line),
                  "worst frame: %.0f ms (%s)\npeak: %zu pictures (%zu KB), %zu text lines\n"
                  "textures not made: %zu, pictures not loaded: %zu\nwatchdog: %s\nsteps:\n",
                  worstMs, worstStep.c_str(), peakPictures, peakBytes / 1024, peakLines,
                  gfx::textureStats().failures, scenes::images().failures(),
                  session::watchdogRunning() ? "running, no trip" : "not running");
    text += line;
    bool allPassed = true;
    for (const std::string& name : order)
    {
        const Outcome& outcome = outcomes[name];
        allPassed = allPassed && outcome.failed == 0;
        std::snprintf(line, sizeof(line), "%s %s: %d runs, %d failed, worst frame %.0f ms%s%s\n",
                      outcome.failed ? "FAIL" : "PASS", name.c_str(), outcome.runs, outcome.failed, outcome.worstMs,
                      outcome.failed ? "; last: " : "", outcome.lastFailure.c_str());
        text += line;
    }
    text += allPassed ? "result: PASS\n" : "result: FAIL\n";
    static bool written = false;
    if (auto saved = files::write(kReportPath, {reinterpret_cast<const uint8_t*>(text.data()), text.size()}); !saved)
        log::warn("autopilot: couldn't write %s: %s", kReportPath, saved.error().english.c_str());
    else if (!std::exchange(written, true))
        log::info("autopilot: the report is %s, rewritten every %.0f s", kReportPath, kStatsSeconds);
}

void logStats()
{
    const auto textures = gfx::textureStats();
    const struct mallinfo heap = mallinfo();
    log::info("autopilot: %d frames, average %.1f ms, worst %.0f ms; %zu pictures (%zu KB; %zu cached, %zu placeholders, "
              "the rest icons), %zu text lines, %zu spare; heap %zu KB free, the largest block %zu KB; textures not "
              "made %zu, pictures not loaded %zu; watchdog %s",
              windowFrames, windowFrames ? windowMs / windowFrames : 0.0, windowWorstMs, textures.pictures,
              textures.bytes / 1024, scenes::images().cachedPictures(), scenes::images().cachedPlaceholders(),
              gfx::textLineCount(), textures.spares, static_cast<size_t>(heap.fordblks) / 1024,
              log::largestBlock() / 1024, textures.failures, scenes::images().failures(),
              session::watchdogRunning() ? "running" : "off");
    windowFrames = 0;
    windowMs = windowWorstMs = 0;
}

void startDownload(const std::string& kindName)
{
    downloading = 1;
    downloadError.clear();
    jobs::run(jobs::Lane::Network, [kindName] {
        themezer::Query query;
        query.kind = kindName == "packs"    ? themezer::Kind::Packs
                     : kindName == "themes" ? themezer::Kind::Themes
                                            : themezer::Kind::Splashes;
        query.page = 1;
        std::string error;
        if (auto page = themezer::fetchPage(query, CancelToken{}); !page)
            error = page.error().english;
        // a pack isn't one file: the app downloads its themes, so the autopilot downloads its first
        else if (const themezer::Item* first = page->items.empty() ? nullptr
                                               : query.kind == themezer::Kind::Packs && !page->items[0].themes.empty()
                                                   ? &page->items[0].themes[0]
                                                   : &page->items[0];
                 !first || first->downloadUrl.empty())
            error = "nothing to download";
        else
        {
            const themezer::Item& item = *first;
            mkdir(kDownloadFolder, 0777);
            const std::string path = std::string(kDownloadFolder) + "/" + kindName + "-" + item.id;
            if (auto saved = themezer::download(item.downloadUrl, path, CancelToken{}, nullptr); !saved)
                error = saved.error().english;
            else
                log::info("autopilot: downloaded %s %s to %s", kindName.c_str(), item.id.c_str(), path.c_str());
        }
        jobs::post([error] {
            downloadError = error;
            downloading = error.empty() ? 2 : 3;
        });
    });
}

void finish()
{
    endStep();
    stepName.clear();
    running = false;
    writeReport(true);
    log::info("autopilot: done, report in %s", kReportPath);
    quit = true;
}

// Runs the steps that take no time; false when the script is over.
bool runInstant()
{
    while (current < script.steps.size())
    {
        const Step& step = script.steps[current];
        if (step.kind == Step::Kind::Name)
            beginStep(step.text);
        else if (step.kind == Step::Kind::Type)
            typed.push_back(step.text == "-" ? std::nullopt : std::optional<std::string>(step.text));
        else if (step.kind == Step::Kind::Stats)
            logStats();
        else if (step.kind == Step::Kind::Quit)
            return false;
        else
            return true;
        ++current;
    }
    if (script.minutes > 0 && secondsSince(startTick) < script.minutes * 60.0)
    {
        current = 0;
        ++loops;
        log::info("autopilot: loop %d", loops);
        return runInstant();
    }
    return false;
}

} // namespace

void start()
{
    FILE* file = std::fopen(kScriptPath, "rb");
    if (!file)
        return;
    std::string text;
    char block[4096];
    for (size_t count; (count = std::fread(block, 1, sizeof(block), file)) > 0 && text.size() < 256 * 1024;)
        text.append(block, count);
    std::fclose(file);
    script = parse(text);
    for (const std::string& error : script.errors)
        log::warn("autopilot: not a command, %s", error.c_str());
    running = !script.steps.empty();
    log::info("autopilot: %zu steps, %d minutes", script.steps.size(), script.minutes);
    startTick = lastTick = windowTick = armGetSystemTick();
    beginStep("start");
}

void frame()
{
    if (!running)
        return;
    // the frame that just ended
    const u64 now = armGetSystemTick();
    double ms = static_cast<double>(armTicksToNs(now - lastTick)) / 1e6;
    lastTick = now;
    // the console asleep (or the app out of focus) for this long, not a stall: the watchdog doesn't count it either
    if (ms > kAsleepMs)
    {
        log::info("autopilot: a frame of %.0f ms: the console was asleep or the app out of focus, not counted", ms);
        ms = 0;
    }
    ++windowFrames;
    windowMs += ms;
    windowWorstMs = std::max(windowWorstMs, ms);
    stepWorstMs = std::max(stepWorstMs, ms);
    if (ms > worstMs)
    {
        worstMs = ms;
        worstStep = stepName;
    }
    const auto textures = gfx::textureStats();
    peakPictures = std::max(peakPictures, textures.pictures);
    peakBytes = std::max(peakBytes, textures.bytes);
    peakLines = std::max(peakLines, gfx::textLineCount());
    if (secondsSince(windowTick) >= kStatsSeconds)
    {
        windowTick = now;
        logStats();
        writeReport(false);
    }

    held = 0;
    if (!runInstant())
    {
        finish();
        return;
    }
    const Step& step = script.steps[current];
    if (step.kind == Step::Kind::Download)
    {
        if (downloading == 0)
            startDownload(step.text);
        if (downloading == 1)
            return;
        if (downloading == 3)
            failStep("download " + step.text + ": " + downloadError);
        downloading = 0;
        ++current;
        return;
    }
    if (step.kind == Step::Kind::Shot)
    {
        shotSettled = scenes::images().coming() == 0 ? shotSettled + 1 : 0;
        if (shotSettled < kShotSettleFrames && ++shotFrames < kShotMaxFrames)
            return;
        if (shotSettled < kShotSettleFrames)
            failStep("shot " + step.text + ": pictures still coming after 30 s");
        takeShot(step.text);
        shotFrames = shotSettled = 0;
        ++current;
        return;
    }
    if (step.kind == Step::Kind::Hold)
        held = step.keys;
    if (++stepFrame >= step.frames)
    {
        stepFrame = 0;
        ++current;
    }
}

uint64_t keys()
{
    return held;
}

bool answers(std::optional<std::string>& answer)
{
    if (!running)
        return false;
    // never the system's keyboard while the script runs: no one is there to close it
    answer = typed.empty() ? std::nullopt : typed.front();
    if (!typed.empty())
        typed.erase(typed.begin());
    log::info("autopilot: the keyboard answers %s", answer ? answer->c_str() : "(cancel)");
    return true;
}

bool quitting()
{
    return quit;
}

} // namespace tz::autopilot

#endif
