#pragma once

#include <cstddef>
#include <string_view>

namespace tz
{

// Which of a language's plural forms a count takes, as an index into the forms a translation gives: CLDR's cardinal
// rules for the app's languages (core/strings's codes), for whole numbers. Japanese, Chinese and Korean have one
// form; Russian and Ukrainian have three (1, 21 / 2, 22 / 5, 11), Polish three too (1 / 2, 22 / 5, 11, 21); the others
// two, singular and plural, where French and Brazilian Portuguese count 0 as singular.
size_t pluralForm(std::string_view language, unsigned long count);

} // namespace tz
