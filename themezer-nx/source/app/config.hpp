// The settings, kept in /Themes/ThemezerNX/settings.json.

#pragma once

#include <set>
#include <string>

namespace tz
{

struct Config
{
    bool music = true;
    bool sfx = true;
    // The start-up check for newer releases of Themezer-NX and NXThemes Installer: it asks GitHub. A missing NXThemes
    // Installer is offered as a download either way.
    bool appUpdateCheck = true;
    // The start-up check of the SD card's items for updates: it sends their IDs and versions to Themezer.
    bool updateCheck = true;
    // The language the app shows, by its code ("de", "zh-Hans"; core/strings' kLanguages), or empty for the console's.
    // Kept as read, so a newer version's code survives; core/strings' chosenLanguage() takes an unknown one as empty.
    std::string language;
    // Migrations done on this SD card ("migrations": {"v3-names": true}), by ID: each runs once. IDs a newer version wrote are kept.
    std::set<std::string> migrations;

    void load();
    void save() const;
};

} // namespace tz
