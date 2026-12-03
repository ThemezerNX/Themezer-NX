# Themezer-NX

A theme manager for the Nintendo Switch by [Themezer](https://themezer.net). Browse themes, splashes and packs from Themezer, or manage the ones on your SD card, then install them with NXThemesInstaller. Search, sort and filter, or use an item's ID.

![Build Themezer-NX](https://github.com/ThemezerNX/Themezer-NX/actions/workflows/build.yml/badge.svg)
![dlCount](https://img.shields.io/github/downloads/ThemezerNX/Themezer-NX/total?color=blue)
![version](https://img.shields.io/github/v/release/ThemezerNX/Themezer-NX)

<p>

  <img src="docs/screenshots/4.0.0/themes-grid.jpg" width="100%" alt="Themezer-NX on a Switch, browsing the most downloaded themes online">

</p>

## Installing

1. There are two ways to install it:
   - **Homebrew App Store:** search for **ThemezerNX** in the [Homebrew App Store](https://hb-app.store/switch/ThemezerNX) and install it.
   - **Manually:** download `themezer-nx.nro` from the [releases](https://github.com/ThemezerNX/Themezer-NX/releases) and put it in `/switch/` on your SD card.
2. Then open Themezer-NX in the Homebrew Menu. Your Switch needs to be connected to the internet. To connect online without connecting to Nintendo, see [90DNS](https://nh-server.github.io/switch-guide/extras/blocking_updates/).

Themes and splashes are installed through [NXThemesInstaller](https://github.com/exelix11/SwitchThemeInjector/releases). If it isn't on the SD card, Themezer-NX offers to download it for you. Alternatively you can download that application via the Homebrew App Store as well, or put `NXThemesInstaller.nro` in `/switch/` yourself.

## Building

You need [devkitPro](https://devkitpro.org/wiki/Getting_Started) with devkitA64, and these packages (`switch-dev` includes libnx):

```sh
dkp-pacman -S switch-dev switch-curl switch-mbedtls switch-sdl2 switch-sdl2_image switch-sdl2_ttf
```

Then:

```sh
make                              # themezer-nx/themezer-nx.nro and themezer-nx.elf
make -C themezer-nx/desktop       # the app for your computer, with SDL2
make -C themezer-nx/desktop test  # unit tests, on your computer (with AddressSanitizer), and the translations check
make -C themezer-nx update-certs  # the newest Mozilla CA list, from curl.se
```

To look at the UI on a computer, run `./desktop/themezer-nx-desktop` from `themezer-nx/`, where `romfs:` is. The desktop build needs SDL2, SDL2_image, SDL2_ttf and curl, and its Makefile looks for SDL2 under `/opt/homebrew`.

### Translations

The app speaks the console's language, or the one picked under Settings > Language (`"language": "<code>"` in `/Themes/ThemezerNX/settings.json`, applied at the next start; a new language goes in `kLanguages` in `core/strings.cpp` too): `themezer-nx/romfs/lang/<code>.json` maps each English text to its translation (Japanese, French, German, Italian, Spanish, Dutch, European and Brazilian Portuguese, Russian, Korean, and Simplified and Traditional Chinese; and Polish, Turkish and Ukrainian, which no console has, so only from the setting), and a text without one shows in English. The English in the code is the key (`source/core/strings.hpp`):

- `tr("Back")` for a text, `trf("Delete “{}”?", name)` to fill in its `{}`s in order.
- `themezer::trError("Couldn't …", kind, detail)` for an error: its message translated, and in English for the log and the report.
- `trn("{} theme", "{} themes", count)` for a text with a count, which fills its first `{}`. Its value in a translation is an array of the language's plural forms (`core/plural.hpp`): one for Japanese, Chinese and Korean, three for Russian, Ukrainian and Polish, two for the rest.
- Give them string literals, both arms of a `?:` at most: `tools/i18n.py` finds the keys in the code. Translate where a text is made, not where it's drawn.

After changing a text, `python3 tools/i18n.py sync` adds it to every language's file, empty, and drops what the code doesn't have any more. `make -C themezer-nx/desktop test` runs `tools/i18n.py check`, which fails on a text that isn't translated, a stale key, a `{}` too many or too few, plural forms of the wrong length, and English left in the code outside `tr()`. English that is never shown (file names, the API's words, the log, what's sent to the developers) is marked `// i18n: English`, or its file is listed in `tools/i18n.py`. Names (Themezer, NXThemes Installer, Hekate, HOME) and the log stay English. Brazilian Portuguese has a file of its own (`pt-BR`); Canadian French and Latin American Spanish use their base language's file, and British and American English the code's text.

To see a language on a computer, start the desktop build with `THEMEZER_LANGUAGE=de` (or `ja`, `zh-Hant`, `fr-CA`...: the Switch's codes). When labels don't fit the hint bar, the longest are cut short to the same width.

CI runs the unit tests and builds on every push, refreshing the CA list before each build and failing if the licence notices are out of date (`tools/make_licenses.py` regenerates them). A `vX.Y.Z` tag publishes a release with the `.nro` and a zipped `.elf`, which has the debug info for looking up a crash's addresses.

## Support

For support, join the [Themezer Discord](https://discord.gg/bBCw6tF).

## Privacy

Apart from the checks below, Themezer-NX sends nothing on its own. It talks to Themezer only for what you ask for: listing, searching and downloading.

The checks are:

- Each time it starts, it asks GitHub for the latest releases of Themezer-NX and NXThemesInstaller. You can turn this off under Settings in the '+' menu.
- Each time it starts, it sends Themezer the ID and version of each theme, splash and pack on your SD card, to see which have updates, so Themezer learns which items you have. You can turn this off under Settings in the '+' menu.
- If the SD card has downloads from Themezer-NX v3, it sends Themezer their old IDs at start, until Themezer has answered once, to give them their current names. This is a one-time migration.

Some error dialogs may have an option **Share error** on Y. Only if you press it does the app send the app's version, the firmware and Atmosphère versions, how the app was launched, its memory use, the error, and the recent log lines, which may include file paths, to Themezer. The report contains no ID of you or your console, and Themezer only keeps it temporarily to investigate the error. Development builds (versions with `-dev`) never send error reports. The code is in `themezer-nx/source/services/reporter.cpp`. Additionally, a crash log may be kept in `/Themes/ThemezerNX/last-session.txt`.

## LLM use

Themezer-NX v4 was programmed with the help of an LLM (Claude): most of its code and docs were written with it, then reviewed and tested on real consoles.

The background music, "Aether", was generated with [Suno](https://suno.com).

## License

Themezer-NX is free software, distributed under the [GNU General Public License v3.0](LICENSE). The libraries it's built with keep their own licenses; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Credits

Themezer-NX's versions were made by:

- **v1 and v2:** suchmememanyskill
- **v3:** suchmememanyskill and [Migush](https://github.com/migushthe2nd)
- **v4:** [Migush](https://github.com/migushthe2nd)

Thanks to [Exelix11](https://github.com/exelix11) for NXThemesInstaller and for help with cURL, to [cJSON](https://github.com/DaveGamble/cJSON) for the JSON library, and to [Lucide](https://lucide.dev) for the icons.