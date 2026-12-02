// make -C desktop test: the console's languages to their files, plural forms, and a translation file read and used.

#include "core/plural.hpp"
#include "core/strings.hpp"

#include <switch.h>

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>

int main()
{
    using namespace tz;

    // every language the Switch has: regional variants without a file of their own take their base language's
    assert(std::string(languageCode(SetLanguage_ENUS)) == "en" && std::string(languageCode(SetLanguage_ENGB)) == "en");
    assert(std::string(languageCode(SetLanguage_FRCA)) == "fr" && std::string(languageCode(SetLanguage_ES419)) == "es");
    assert(std::string(languageCode(SetLanguage_PT)) == "pt" && std::string(languageCode(SetLanguage_PTBR)) == "pt-BR");
    assert(std::string(languageCode(SetLanguage_ZHCN)) == "zh-Hans" &&
           std::string(languageCode(SetLanguage_ZHHANS)) == "zh-Hans");
    assert(std::string(languageCode(SetLanguage_ZHTW)) == "zh-Hant" &&
           std::string(languageCode(SetLanguage_ZHHANT)) == "zh-Hant");
    assert(std::string(languageCode(SetLanguage_JA)) == "ja" && std::string(languageCode(SetLanguage_KO)) == "ko");
    assert(std::string(languageCode(99)) == "en");
    for (int language = 0; language < SetLanguage_Total; ++language)
    {
        const std::string code = languageCode(language);
        assert(code == "en" || std::filesystem::exists("../romfs/lang/" + code + ".json"));
    }

    // the language setting: one of the app's languages, else the console's (missing, empty or unknown: System)
    assert(std::string(chosenLanguage("", SetLanguage_DE)) == "de");
    assert(std::string(chosenLanguage("zh-Hans", SetLanguage_ENUS)) == "zh-Hans");
    assert(std::string(chosenLanguage("ko", SetLanguage_FR)) == "ko");
    assert(std::string(chosenLanguage("en", SetLanguage_JA)) == "en");
    assert(std::string(chosenLanguage("xx", SetLanguage_PTBR)) == "pt-BR");
    assert(std::string(chosenLanguage("ZH-HANS", SetLanguage_IT)) == "it");
    assert(std::string(languageName("zh-Hant")) == "繁體中文" && languageName("") == nullptr && !languageName("xx"));
    for (const Language& option : kLanguages)
    {
        const std::string code = option.code;
        assert(code == "en" || std::filesystem::exists("../romfs/lang/" + code + ".json"));
    }
    // and every language with a file can be chosen
    for (const auto& file : std::filesystem::directory_iterator("../romfs/lang"))
        assert(languageName(file.path().stem().string()));

    assert(pluralForm("en", 1) == 0 && pluralForm("en", 0) == 1 && pluralForm("de", 2) == 1);
    assert(pluralForm("fr", 0) == 0 && pluralForm("fr", 1) == 0 && pluralForm("fr", 2) == 1);
    assert(pluralForm("pt-BR", 0) == 0 && pluralForm("pt-BR", 2) == 1 && pluralForm("pt", 0) == 1);
    assert(pluralForm("ja", 5) == 0 && pluralForm("zh-Hant", 1) == 0 && pluralForm("ko", 2) == 0);
    assert(pluralForm("ru", 1) == 0 && pluralForm("ru", 21) == 0 && pluralForm("ru", 11) == 2);
    assert(pluralForm("ru", 2) == 1 && pluralForm("ru", 24) == 1 && pluralForm("ru", 12) == 2);
    assert(pluralForm("uk", 1) == 0 && pluralForm("uk", 22) == 1 && pluralForm("uk", 11) == 2 && pluralForm("uk", 0) == 2);
    assert(pluralForm("pl", 1) == 0 && pluralForm("pl", 2) == 1 && pluralForm("pl", 24) == 1 && pluralForm("pl", 5) == 2);
    assert(pluralForm("pl", 21) == 2 && pluralForm("pl", 12) == 2 && pluralForm("pl", 0) == 2 && pluralForm("pl", 101) == 2);
    assert(pluralForm("tr", 1) == 0 && pluralForm("tr", 0) == 1 && pluralForm("tr", 2) == 1);
    assert(std::string(chosenLanguage("uk", SetLanguage_RU)) == "uk" && std::string(languageName("tr")) == "Türkçe");
    assert(pluralForm("ru", 5) == 2 && pluralForm("ru", 0) == 2 && pluralForm("ru", 111) == 2);

    assert(format("{} of {}", {"1", "3"}) == "1 of 3");
    assert(format("{} and {}", {"one"}) == "one and {}");
    assert(format("no braces", {"x"}) == "no braces");

    // English: the code's own texts
    loadTranslations("en");
    assert(std::string(tr("Back")) == "Back");
    assert(trn("{} theme", "{} themes", 1) == "1 theme" && trn("{} theme", "{} themes", 3) == "3 themes");

    // a file as romfs: has it, from a folder of its own
    const auto folder = std::filesystem::temp_directory_path() / "themezer-strings-test";
    std::filesystem::create_directories(folder / "romfs:" / "lang");
    {
        FILE* file = std::fopen((folder / "romfs:" / "lang" / "ru.json").c_str(), "wb");
        std::fputs(R"({"Back": "Назад", "Open": "", "{} themes": ["{} тема", "{} темы", "{} тем"],
                       "{} items": ["{} элемент", ""], "Delete “{}”?": "Удалить «{}»?"})",
                   file);
        std::fclose(file);
    }
    const auto before = std::filesystem::current_path();
    std::filesystem::current_path(folder);
    loadTranslations("en");
    // another language's text without loading it: its own, else the loaded language's
    assert(trIn("Back", "ru") == "Назад" && trIn("Open", "ru") == "Open" && trIn("Back", "xx") == "Back");
    assert(trIn("Back", "en") == "Back");
    loadTranslations("ru");
    assert(trIn("Back", "en") == "Back" && trIn("Search", "xx") == "Search" && trIn("Back", "xx") == "Назад");
    std::filesystem::current_path(before);
    assert(std::string(language()) == "ru");
    assert(std::string(tr("Back")) == "Назад");
    assert(std::string(tr("Open")) == "Open"); // empty: not translated yet
    assert(std::string(tr("Search")) == "Search");
    assert(trf("Delete “{}”?", "x") == "Удалить «x»?");
    assert(trn("{} theme", "{} themes", 1) == "1 тема" && trn("{} theme", "{} themes", 3) == "3 темы");
    assert(trn("{} theme", "{} themes", 11) == "11 тем" && trn("{} theme", "{} themes", 22) == "22 темы");
    assert(trn("{} item", "{} items", 2) == "2 items"); // a form missing: the English
    // a language without a file: English
    loadTranslations("xx");
    assert(std::string(tr("Back")) == "Back");
    std::filesystem::remove_all(folder);
    std::puts("strings_test: ok");
}
