// Zandex: the preferred languages from the environment, in GLib's order
// (LANGUAGE, a colon-separated list, then LC_ALL, LC_MESSAGES, LANG), without
// GLib.
#include "shell/common/language_util.h"

#include <cstdlib>
#include <string>
#include <vector>

#include "base/i18n/rtl.h"
#include "base/strings/string_split.h"

namespace electron {

std::vector<std::string> GetPreferredLanguages() {
  std::vector<std::string> names;
  for (const char* var : {"LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"}) {
    const char* value = getenv(var);
    if (!value || !*value)
      continue;
    if (std::string_view(var) == "LANGUAGE") {
      for (const auto& part : base::SplitString(
               value, ":", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY))
        names.push_back(part);
    } else {
      names.push_back(value);
    }
    break;
  }
  std::vector<std::string> languages;
  for (std::string name : names) {
    // "en_US.UTF-8@euro" -> "en_US"
    name = name.substr(0, name.find_first_of(".@"));
    if (name.empty() || name == "C" || name == "POSIX")
      continue;
    languages.push_back(base::i18n::GetCanonicalLocale(name));
  }
  return languages;
}

}  // namespace electron
