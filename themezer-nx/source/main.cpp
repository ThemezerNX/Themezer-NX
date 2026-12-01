#include "app/app.hpp"

#include "sys/log.hpp"
#include "sys/session.hpp"
#include <exception>
#include <cstdio>
#include <cstdlib>
#ifndef TZ_DESKTOP
#include <switch.h>
#endif

int main(int argc, char** argv)
{
#ifdef TZ_DESKTOP
    if (argc > 1 && std::string_view(argv[1]) == "--test-https")
        return themezerDesktopTestHttps(argc, argv);
#endif
    std::set_terminate([] {
        // what was thrown, for the journal: "std::bad_alloc" is the heap without a piece big enough
        const char* why = "no exception"; // i18n: English (the journal)
        try
        {
            if (const auto thrown = std::current_exception())
                std::rethrow_exception(thrown);
        }
        catch (const std::exception& e)
        {
            why = e.what();
        }
        catch (...)
        {
            why = "an unknown exception"; // i18n: English
        }
        std::fputs("Themezer-NX: the app stopped on a fatal error\n", stderr); // i18n: English
        tz::session::saveFatal(why);
#ifndef TZ_DESKTOP
        // not abort: in homebrew that returns to hbloader, which unloads the app while its other threads still run,
        // and the first of them to wake crashed in code no longer there (run 11). A break ends the whole process,
        // and Atmosphere's crash report keeps this thread's stack, the throw in it.
        svcBreak(BreakReason_Panic, 0, 0);
#endif
        std::abort();
    });
    // where hbmenu started it from, "sdmc:/switch/themezer-nx.nro", for updating it
    return tz::App::get().run(argc > 0 ? argv[0] : nullptr);
}
