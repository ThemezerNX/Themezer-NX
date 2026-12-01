#pragma once

#include "domain/session.hpp"

namespace tz::session
{
std::optional<report::Report> takeLastSession();
void begin();
void frame();
// The main loop's current phase (a string literal), named in the journal when a frame stalls.
void phase(const char* name);
// The phase set last.
const char* currentPhase();
// The stall watchdog is running (development builds).
bool watchdogRunning();
void holdWatch(bool held);
void saveNow();
void saveFatal(const char* why) noexcept;
void end();
#ifdef TZ_DESKTOP
void simulate(const std::string& kind);
#endif
}
