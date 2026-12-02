#include "services/reporter.hpp"

#include "core/strings.hpp"
#include "sys/log.hpp"
#include "ui/overlays.hpp"
#include <string_view>
#include <switch.h>

namespace tz::report
{
namespace
{
void send(Report report)
{
    if (R_SUCCEEDED(setsysInitialize()))
    {
        SetSysFirmwareVersion version{};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&version)))
            report.firmware = version.display_version;
        setsysExit();
    }
    if (R_SUCCEEDED(splInitialize()))
    {
        u64 version = 0;
        if (R_SUCCEEDED(splGetConfig(static_cast<SplConfigItem>(65000), &version)))
            report.atmosphere = std::to_string((version >> 56) & 255) + "." + std::to_string((version >> 48) & 255) +
                                "." + std::to_string((version >> 40) & 255);
        splExit();
    }
    std::string url = "https://api.themezer.net/switch/app/v1/reports";
#ifdef TZ_DESKTOP
    if (const char* override = themezerDesktopReportUrl())
        url = override;
#endif
    // only releases send, as in Themezer-3DS: a development build's errors are the developer's own, also a crashed
    // development session's that a release shares later
    if (std::string_view(APP_VERSION).contains("-dev") || report.version.contains("-dev"))
    {
        log::info("A development build doesn't send the report (%zu bytes)", toJson(report).size());
        ui::toast(tr("Not sent: development builds don't share errors"));
        return;
    }
    jobs::run(jobs::Lane::Network,
              [url, body = toJson(report)] {
                  auto response = net::post(url, body, "application/json");
                  bool ok = response.curlCode == 0 && response.status == 204;
                  jobs::post([ok] { ui::toast(ok ? tr("Error shared. Thanks!") : tr("Couldn't share the error")); });
              });
}
} // namespace

void share(const themezer::Error& error)
{
    if (!themezer::shareable(error.kind)) return;
    // in English for the developers: the message as the code has it, not as the player saw it
    Report report{APP_VERSION, "unknown", "unknown", error.kind, error.english, error.detail, log::tail()};
    const auto launch = appletGetAppletType();
    report.launch = launch == AppletType_Application || launch == AppletType_SystemApplication ? "application" : "applet";
    const auto memory = log::memory();
    report.memoryUsed = memory.used;
    report.memoryAvailable = memory.available;
    send(std::move(report));
}

void shareLastSession(Report report)
{
    send(std::move(report));
}
} // namespace tz::report
