// Translations. The English text is the key: tr("Install") gives the text in the console's language when a translation
// file has it (romfs:/lang/<code>.json, an object of English to translated text), and the English otherwise. "{}" in a
// text is filled in by format(), in order. The keys are the string literals in tr(), trf() and trn(), which
// tools/i18n.py finds: give them literals, not variables.

#pragma once

#include <initializer_list>
#include <string>
#include <string_view>

namespace tz
{

// The file of a language of the console (a SetLanguage), or "en" for English and anything without one: a regional
// variant without a file of its own takes its base language's.
const char* languageCode(int setLanguage);
// A language the app can be set to, by its code and its name in itself ("Deutsch").
struct Language
{
    const char* code;
    const char* name;
};
// English and every language with a file, in the order the setting lists them. Polish, Turkish and Ukrainian are only
// here: no console has them as its language.
extern const Language kLanguages[16];
// The language to show: the setting's ("de"; Config::language) when it is one of kLanguages, and the console's
// otherwise, so a missing, empty or unknown setting follows the console.
const char* chosenLanguage(std::string_view setting, int setLanguage);
// The name of the language with that code in itself, or nullptr for none of kLanguages.
const char* languageName(std::string_view code);
// Loads romfs:/lang/<code>.json; "en", or a file that isn't there, leaves the English. Once, before anything is shown:
// workers make texts too.
void loadTranslations(const char* code);
// The code loadTranslations had: "de", "zh-Hans"...
const char* language();

const char* tr(const char* english);
// The text in another language than the one loaded, read from its file each time: for a few texts, such as asking
// whether to restart into that language. tr()'s when that language doesn't have it.
std::string trIn(const char* english, std::string_view language);

// Replaces each "{}" in pattern with the next argument.
std::string format(std::string_view pattern, std::initializer_list<std::string_view> args);

template <class... Args>
std::string trf(const char* english, const Args&... args)
{
    return format(tr(english), {std::string_view(args)...});
}

// trn()'s text before format() fills it in.
const char* trPlural(const char* one, const char* other, unsigned long count);

// The form of a text for a count, which fills its first "{}". English has one and other (count 1, and the rest); a
// translation file has the other's text as the key, and an array of the language's forms as the value, in the order of
// core/plural.hpp's pluralForm(): "{} themes": ["{} тема", "{} темы", "{} тем"].
template <class... Args>
std::string trn(const char* one, const char* other, unsigned long count, const Args&... args)
{
    const std::string number = std::to_string(count);
    return format(trPlural(one, other, count), {std::string_view(number), std::string_view(args)...});
}

} // namespace tz
