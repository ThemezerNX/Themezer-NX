#include "core/strings.hpp"

#include "core/plural.hpp"
#include "libs/cJSON.h"

#include <switch.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace tz
{

namespace
{
// a text's forms: one, or a plural's (trn())
std::unordered_map<std::string, std::vector<std::string>> translations;
std::string code = "en";
} // namespace

const char* languageCode(int setLanguage)
{
    switch (setLanguage)
    {
    case SetLanguage_JA:
        return "ja";
    case SetLanguage_FR:
    case SetLanguage_FRCA:
        return "fr";
    case SetLanguage_DE:
        return "de";
    case SetLanguage_IT:
        return "it";
    case SetLanguage_ES:
    case SetLanguage_ES419:
        return "es";
    case SetLanguage_ZHCN:
    case SetLanguage_ZHHANS:
        return "zh-Hans";
    case SetLanguage_ZHTW:
    case SetLanguage_ZHHANT:
        return "zh-Hant";
    case SetLanguage_KO:
        return "ko";
    case SetLanguage_NL:
        return "nl";
    case SetLanguage_PT:
        return "pt";
    case SetLanguage_PTBR:
        return "pt-BR";
    case SetLanguage_RU:
        return "ru";
    default: // American and British English, and anything newer
        return "en";
    }
}

const Language kLanguages[16] = {
    {"en", "English"},     {"de", "Deutsch"},    {"es", "Español"},   {"fr", "Français"},
    {"it", "Italiano"},    {"nl", "Nederlands"}, {"pl", "Polski"},    {"pt", "Português"},
    {"pt-BR", "Português (Brasil)"},             {"tr", "Türkçe"},    {"ru", "Русский"},
    {"uk", "Українська"},  {"ja", "日本語"},     {"ko", "한국어"},    {"zh-Hans", "简体中文"},
    {"zh-Hant", "繁體中文"},
};

const char* languageName(std::string_view code)
{
    for (const Language& language : kLanguages)
    {
        if (code == language.code)
            return language.name;
    }
    return nullptr;
}

const char* chosenLanguage(std::string_view setting, int setLanguage)
{
    for (const Language& language : kLanguages)
    {
        if (setting == language.code)
            return language.code;
    }
    return languageCode(setLanguage);
}

namespace
{
// romfs:/lang/<code>.json parsed, or nullptr: no such file, or not JSON
cJSON* readLanguage(std::string_view language)
{
    const std::string path = "romfs:/lang/" + std::string(language) + ".json";
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return nullptr;
    std::string text;
    char chunk[4096];
    while (const size_t length = std::fread(chunk, 1, sizeof(chunk), file))
        text.append(chunk, length);
    std::fclose(file);
    return cJSON_Parse(text.c_str());
}
} // namespace

void loadTranslations(const char* language)
{
    translations.clear();
    code = language;
    if (code == "en")
        return;
    cJSON* root = readLanguage(code);
    const cJSON* entry = nullptr;
    cJSON_ArrayForEach(entry, root)
    {
        // an empty text isn't translated yet
        std::vector<std::string> forms;
        if (cJSON_IsString(entry) && *entry->valuestring)
            forms.emplace_back(entry->valuestring);
        const cJSON* array = cJSON_IsArray(entry) ? entry : nullptr;
        const cJSON* form = nullptr;
        cJSON_ArrayForEach(form, array)
        {
            if (!cJSON_IsString(form) || !*form->valuestring)
            {
                forms.clear();
                break;
            }
            forms.emplace_back(form->valuestring);
        }
        if (!forms.empty() && entry->string)
            translations.emplace(entry->string, std::move(forms));
    }
    cJSON_Delete(root);
}

std::string trIn(const char* english, std::string_view language)
{
    if (language == "en")
        return english;
    cJSON* root = readLanguage(language);
    const cJSON* entry = cJSON_GetObjectItemCaseSensitive(root, english);
    std::string text = cJSON_IsString(entry) && *entry->valuestring ? entry->valuestring : tr(english);
    cJSON_Delete(root);
    return text;
}

const char* language()
{
    return code.c_str();
}

const char* tr(const char* english)
{
    if (translations.empty())
        return english;
    auto it = translations.find(english);
    return it == translations.end() ? english : it->second.front().c_str();
}

const char* trPlural(const char* one, const char* other, unsigned long count)
{
    auto it = translations.find(other);
    if (it == translations.end())
        return count == 1 ? one : other;
    const std::vector<std::string>& forms = it->second;
    return forms[std::min(pluralForm(code, count), forms.size() - 1)].c_str();
}

std::string format(std::string_view pattern, std::initializer_list<std::string_view> args)
{
    std::string out;
    out.reserve(pattern.size() + 32);
    auto arg = args.begin();
    for (size_t i = 0; i < pattern.size(); ++i)
    {
        if (pattern[i] == '{' && i + 1 < pattern.size() && pattern[i + 1] == '}' && arg != args.end())
        {
            out.append(*arg++);
            ++i;
        }
        else
        {
            out += pattern[i];
        }
    }
    return out;
}

} // namespace tz
