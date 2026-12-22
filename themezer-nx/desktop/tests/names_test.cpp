// make -C desktop test: what theme, splash and pack names say, Themezer's and Themezer-NX's, and download names.

#include "domain/names.hpp"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <string>

namespace
{

tz::names::Parts file(const char* name, bool expected = true)
{
    tz::names::Parts parts;
    const bool parsed = tz::names::parseFile(name, parts);
    if (parsed != expected)
        std::printf("%s: %s\n", name, parsed ? "parsed" : "not parsed");
    assert(parsed == expected);
    return parts;
}

void is(const tz::names::Parts& parts, const char* name, const char* author, int target, const char* id)
{
    if (parts.name != name || parts.author != author || parts.target != target || parts.id != id)
        std::printf("got \"%s\" by \"%s\", part %d, ID \"%s\"\n", parts.name.c_str(), parts.author.c_str(), parts.target,
                    parts.id.c_str());
    assert(parts.name == name && parts.author == author && parts.target == target && parts.id == id);
}

} // namespace

int main()
{
    using tz::names::File;
    const auto leaf = [](const File& name) { return name.path("/Themes").substr(8); };

    is(file("Assassin's Creed Odyssey by migush (Home Menu, JAG Layout by migush) (Themezer-TE204).nxtheme"),
       "Assassin's Creed Odyssey", "migush", 0, "E204");
    is(file("Forest Pixel Locksreen by soulsart (Lockscreen) (Themezer-T1E93E).nxtheme"), "Forest Pixel Locksreen",
       "soulsart", 1, "1E93E");
    // a layout with brackets, a comma and a dash of its own; a name with " by " in it
    is(file("Stand by Me by The Band (All Apps, Left-Aligned (v2), Big by Someone) (Themezer-T1A).nxtheme"),
       "Stand by Me", "The Band", 2, "1A");
    is(file("MASHI ORQUESTEY by six-seven-six-one (Themezer-S19CE2).bmp"), "MASHI ORQUESTEY", "six-seven-six-one", -1,
       "19CE2");
    is(file("Yoshi by Nintendo (Player Select) (Themezer Remote Install).nxtheme"), "Yoshi", "Nintendo", 4, "");
    // downloaded before it was published: the part, no ID
    is(file("Draft by Me (News, Clean Layout by X).nxtheme"), "Draft", "Me", 6, "");

    is(file("Forest Pixel Home Menu by soulsart (Home Menu-1E93D).nxtheme"), "Forest Pixel Home Menu", "soulsart", 0,
       "1E93D");
    is(file("Forest Pixel Locksreen by soulsart (Lock Screen-1E93E).nxtheme"), "Forest Pixel Locksreen", "soulsart", 1,
       "1E93E");
    is(file("Pikachu, Eevee by Ash (User Page-AB12C).nxtheme"), "Pikachu, Eevee", "Ash", 5, "AB12C");
    is(file("gatinho by gabriye (splash-1EB6B).bmp"), "gatinho", "gabriye", -1, "1EB6B");
    is(file("Far by Away (remote-splash-R12AB).bmp"), "Far", "Away", -1, "R12AB");

    is(file("my theme (Settings).nxtheme"), "my theme", "", 3, "");
    file("cool theme.nxtheme", false);
    file("no parts by anyone (nothing).nxtheme", false);
    file("Theme by Someone (Themezer-Tips).nxtheme", false);

    tz::names::Parts pack;
    assert(tz::names::parseFolder("Pixel Forest by soulsart (Themezer-P1E93C)", pack));
    is(pack, "Pixel Forest", "soulsart", -1, "1E93C");
    assert(tz::names::parseFolder("Pixel Forest by soulsart (1E93C)", pack));
    is(pack, "Pixel Forest", "soulsart", -1, "1E93C");
    // Themezer's names without the letter, now its IDs don't overlap; an ID needs no author, a copy suffix is no ID
    assert(tz::names::parseFolder("Pixel Forest by soulsart (Themezer-1E93C)", pack) && !pack.v3Name);
    is(pack, "Pixel Forest", "soulsart", -1, "1E93C");
    assert(tz::names::parseFolder("Pixel Forest (Themezer-1E93C) (2)", pack));
    is(pack, "Pixel Forest", "", -1, "1E93C");
    is(file("Forest by soulsart (Home Menu) (Themezer-1E93D).nxtheme"), "Forest", "soulsart", 0, "1E93D");
    is(file("Splash by author (Themezer-19CE2).bmp"), "Splash", "author", -1, "19CE2");
    assert(!tz::names::parseFolder("My themes (old)", pack));
    assert(!tz::names::parseFolder("My themes (cafe)", pack));
    assert(!tz::names::parseFolder("Not hex by Someone (zzz)", pack));
    assert(!tz::names::parseFolder("Zelda", pack));

    // which names are Themezer-NX 3's, whose IDs can be from before Themezer's changed, and which are Themezer's
    assert(file("Forest Pixel Home Menu by soulsart (Home Menu-1E93D).nxtheme").v3Name);
    assert(file("gatinho by gabriye (splash-1EB6B).bmp").v3Name);
    assert(!file("MASHI ORQUESTEY by six-seven-six-one (Themezer-S19CE2).bmp").v3Name);
    assert(!file("Yoshi by Nintendo (Player Select) (Themezer Remote Install).nxtheme").v3Name);
    assert(!file("my theme (Settings).nxtheme").v3Name);
    assert(tz::names::parseFolder("Pixel Forest by soulsart (1E93C)", pack) && pack.v3Name);
    assert(tz::names::parseFolder("Pixel Forest by soulsart (Themezer-P1E93C)", pack) && !pack.v3Name);

    is(file(leaf({"Forest", "soulsart", 1, "1E93E", false}).c_str()), "Forest", "soulsart", 1, "1E93E");
    is(file(leaf({"cat", "me", -1, "1EB6B", true}).c_str()), "cat", "me", -1, "1EB6B");
    assert(tz::names::parseFolder(tz::names::packFolder("Pixel Forest", "soulsart", "1E93C"), pack));
    is(pack, "Pixel Forest", "soulsart", -1, "1E93C");

    // the letter dropped from a Themezer ID, the rest of the name kept; remote install codes and other names as they are
    using tz::names::plainId;
    assert(plainId("Forest by soulsart (Home Menu, JAG Layout by migush) (Themezer-T1E93D).nxtheme") ==
           "Forest by soulsart (Home Menu, JAG Layout by migush) (Themezer-1E93D).nxtheme");
    assert(plainId("MASHI ORQUESTEY by six-seven-six-one (Themezer-S19CE2).bmp") ==
           "MASHI ORQUESTEY by six-seven-six-one (Themezer-19CE2).bmp");
    assert(plainId("Pixel Forest by soulsart (Themezer-P1E93C)") == "Pixel Forest by soulsart (Themezer-1E93C)");
    assert(plainId("Forest (themezer-t1e93d) (2).nxtheme") == "Forest (Themezer-1E93D) (2).nxtheme");
    assert(plainId("Forest by soulsart (Themezer-1E93D).nxtheme") == "Forest by soulsart (Themezer-1E93D).nxtheme");
    assert(plainId("Far by Away (Themezer-RAB12Z).bmp") == "Far by Away (Themezer-RAB12Z).bmp");
    assert(plainId("Yoshi by Nintendo (Player Select) (Themezer Remote Install).nxtheme") ==
           "Yoshi by Nintendo (Player Select) (Themezer Remote Install).nxtheme");
    assert(plainId("Far by Away (remote-splash-R12AB).bmp") == "Far by Away (remote-splash-R12AB).bmp");
    assert(plainId("cool theme.nxtheme") == "cool theme.nxtheme");
    assert(leaf({"Forest", "soulsart", 1, "1E93E", false}) == "Forest by soulsart (Lockscreen) (Themezer-1E93E).nxtheme");
    assert(leaf({"cat", "me", -1, "1EB6B", true}) == "cat by me (Themezer-1EB6B).bmp");
    // the characters the server's sanitizeFilenameSegment drops (\ ~ # * { } / : < > ? | "), with its outputs for these
    assert(tz::names::safe("Fire ~ Ice #1 {Remix} by *me*") == "Fire Ice 1 Remix by me");
    assert(tz::names::safe("a\\b/c:d<e>f?g|h\"i") == "abcdefghi");
    assert(tz::names::safe("~#{}").empty());
    assert(tz::names::safe("Caf\u00e9 ~ d\u00e9j\u00e0 #2") == "Cafe deja 2");

    // ASCII only: the console answers 2001-0001 (path not found) to making these, as 4.0.1's reports show
    using tz::names::packFolder;
    using tz::names::safe;
    assert(packFolder("TOTAL CHAOS \u2014 Theme", "prismsteel23092", "193E9") ==
           "TOTAL CHAOS - Theme by prismsteel23092 (Themezer-193E9)");
    assert(packFolder("nu gundam thema", "\uAE40\uC900\uD658", "194D7") == "nu gundam thema by _ (Themezer-194D7)");
    assert(leaf({"reze\uFF08all aapps menu", "Henr11y", 2, "132CB", false}) ==
           "reze(all aapps menu by Henr11y (All Apps) (Themezer-132CB).nxtheme");
    assert(safe("Black Clover \U0001F340") == "Black Clover _");
    assert(leaf({"\u9ED1\u7816\u4E86", "Soos", -1, "19D09", true}) == "_ by Soos (Themezer-19D09).bmp");
    assert(safe("CONFIGURA\u00C7\u00D5ES SPG") == "CONFIGURACOES SPG");
    assert(safe("P\u00C1GINA DE JOGOS") == "PAGINA DE JOGOS");
    assert(safe("Colombina by \u043C\u0430\u0440\u0444\u0430-\u0441\u043C\u0438\u0440\u043D\u043E\u0432\u0430") ==
           "Colombina by _-_");
    // a run is one "_", spaces still part them; an emoji's variation selector is in its run
    assert(safe("\u7F8E\u5973\u4E3B\u9898 \u4E2D\u56FD\u5973\u5B69") == "_ _");
    assert(safe("Cozy Campout \U0001F3D5\uFE0F Blue") == "Cozy Campout _ Blue");
    assert(safe("Reisen Touhou \U0001F407\U0001FABB") == "Reisen Touhou _");
    assert(safe("luoxiaohei-\u7F57\u5C0F\u9ED1") == "luoxiaohei-_");
    assert(safe("Naruto \u2013 Shinobi") == "Naruto - Shinobi");
    // two letters, a combining accent, curly quotes, fullwidth and odd spaces, what's dropped after mapping
    assert(safe("Stra\u00DFe \u00C6on \u0152uvre") == "Strasse AEon OEuvre");
    assert(safe("Cafe\u0301") == "Cafe");
    assert(safe("Mario\u2019s \u201CBest\u201D\u2026 ever") == "Mario's Best... ever");
    assert(safe("\uFF21\uFF22\u3000\uFF03\uFF11") == "AB 1");
    assert(safe("a\u00A0b") == "a b");
    // a byte that doesn't start a character, or one cut short, is "_" too
    assert(safe("a\xFF\xFE" "b") == "a_b");
    assert(safe("a\xE4\xB8") == "a_");
    // ASCII written long is no way around it either
    assert(safe("a\xE0\x81\x81") == "a_");
    for (const char* name : {"TOTAL CHAOS \u2014 Theme", "\uAE40\uC900\uD658", "\U0001F340\u00E9\u0416", "\xC3",
                             "a\xE0\x81\x81", "\xF0\x80\x80\xAF", "\xC0\xAF"})
    {
        const std::string out = safe(name);
        assert(std::all_of(out.begin(), out.end(), [](char c) { return c >= 0x20 && c < 0x7F; }));
    }

    // What's on the SD card already keeps its name and is found by its ID, as the new name is
    assert(tz::names::parseFolder("TOTAL CHAOS \u2014 Theme by prismsteel23092 (Themezer-193E9)", pack));
    is(pack, "TOTAL CHAOS \u2014 Theme", "prismsteel23092", -1, "193E9");
    assert(tz::names::parseFolder(packFolder("TOTAL CHAOS \u2014 Theme", "prismsteel23092", "193E9"), pack));
    is(pack, "TOTAL CHAOS - Theme", "prismsteel23092", -1, "193E9");
    assert(tz::names::parseFolder(packFolder("nu gundam thema", "\uAE40\uC900\uD658", "194D7"), pack));
    is(pack, "nu gundam thema", "_", -1, "194D7");
    is(file("\u9ED1\u7816\u4E86 by Soos (Themezer-19D09).bmp"), "\u9ED1\u7816\u4E86", "Soos", -1, "19D09");
    is(file(leaf({"\u9ED1\u7816\u4E86", "Soos", -1, "19D09", true}).c_str()), "_", "Soos", -1, "19D09");
    is(file("reze\uFF08all aapps menu by Henr11y (All Apps, Right Rounded by mike89101) (Themezer-132CB).nxtheme"),
       "reze\uFF08all aapps menu", "Henr11y", 2, "132CB");
    const std::string reze =
        leaf({"reze\uFF08all aapps menu", "Henr11y", 2, "132CB", false});
    is(file(reze.c_str()), "reze(all aapps menu", "Henr11y", 2, "132CB");
    assert(tz::names::idInFileName("Black Clover \U0001F340 by IAmSoGood (Home Menu) (Themezer-1F3A8).nxtheme")->id ==
           "1F3A8");

    // The limit counts the directory, slash, extension and temporary suffix, after ASCII conversion.
    const std::string folder = "/Themes/ThemezerNX";
    File big{"X", "Artist", 4, "ABCDEF0123456789", false};
    const size_t fit = 235 - big.path(folder).size() + 1;
    for (size_t size : {fit - 1, fit, fit + 1, fit + 500})
    {
        big.name.assign(size, 'X');
        const std::string path = big.path(folder);
        assert(path.size() + 5 == (size < fit ? 239 : 240));
        assert(path.ends_with(" by Artist (Player Select) (Themezer-ABCDEF0123456789).nxtheme"));
        assert(big.path(folder, 99).size() + 5 == 240);
    }
    big.name = "My title";
    big.author.assign(500, 'Z');
    assert(big.path(folder).starts_with(folder + "/My title by Z"));
    big.name.assign(500, 'X');
    assert(big.path(folder).size() == 235 && big.path(folder).contains("X by Z"));
    assert(big.path(std::string(220, 'd')).empty());
    assert(big.path("/Themes/\u4E16").empty());
    big.id = "../foo";
    assert(big.path(folder).empty());

    using tz::names::packPath;
    const std::vector<File> members{{"N", "A", 0, "2132F", false}};
    assert(packPath("/Themes/My pack", "New", "Artist", "AF", members) == "/Themes/My pack");
    const std::string compact = packPath("", std::string(250, 'p'), "Artist", "AF", members);
    assert(compact == folder + "/Pack (Themezer-AF)");
    assert(packPath("/Themes/" + std::string(210, 'p'), "Short", "Artist", "AF", members) == compact);
    assert(tz::names::parseFolder(compact.substr(folder.size() + 1), pack) && pack.id == "AF");

    // Only the final marker determines whether a file is remote. Embedded IDs remain title text.
    const char* remote = "My theme (Themezer-TAC) by A (Player Select) (THEMEZER REMOTE INSTALL) (2) (3).nxtheme";
    is(file(remote), "My theme (Themezer-TAC)", "A", 4, "");
    assert(!tz::names::idInFileName(remote) && plainId(remote) == remote);
    is(file("Title (Themezer Remote Install).v1 by A (Home Menu) (Themezer-AC).nxtheme"),
       "Title (Themezer Remote Install).v1", "A", 0, "AC");

    // One provenance reader, independent of case and copy suffixes; the last real tag wins.
    const auto last = tz::names::idInFileName("Old (Themezer-TABC) by me (tHeMeZeR-tDeF) (2).nxtheme");
    assert(last && last->id == "DEF");
    assert(tz::names::fromThemezer("/Themes/Korn (THEMEZER-t1ed6c) (2).nxtheme"));
    assert(tz::names::fromThemezer("Plain (themezer-1ed6c).bmp"));
    assert(tz::names::fromThemezer("Copy by me (Home Menu-1E93D) (2).nxtheme"));
    assert(!tz::names::fromThemezer("/Themes/(Themezer-TABC)/download.nxtheme"));
    for (const char* name : {"Mario (2).nxtheme", "Mario (Themezer-).nxtheme", "Mario (Themezer-TG1).nxtheme",
                             "Mario (12345).bmp", "Mario.nxtheme"})
        assert(!tz::names::fromThemezer(name));
    is(file("Korn by me (Home Menu) (themezer-t1ed6c) (2).nxtheme"), "Korn", "me", 0, "1ED6C");

    std::printf("names: all good\n");
    return 0;
}
