#pragma once

#include "domain/session.hpp"

namespace tz::session
{
std::optional<report::Report> takeLastSession();
void begin();
void frame();
// The main loop's current phase (a string literal), named in the journal when a frame stalls.
void phase(const char* name);
void holdWatch(bool held);
void saveNow();
void saveFatal() noexcept;
void end();
#ifdef TZ_DESKTOP
void simulate(const std::string& kind);
#endif
}
