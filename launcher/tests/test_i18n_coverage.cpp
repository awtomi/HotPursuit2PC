// The error and status texts the launcher's jobs show have a row in the language table: the sources are read and every one of
// their literals is looked up (a new message without translations fails here).
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>

#include "i18n.h"
#include "minitest.h"

static std::string Source(const char* name) {
  std::ifstream in(std::filesystem::path(HP2_SOURCE_DIR) / "launcher" / "src" / name, std::ios::binary);
  std::stringstream s;
  s << in.rdbuf();
  return s.str();
}

// The literals following `before` (adjacent pieces joined, as the compiler joins them; \" and \\ unescaped).
static int Missing(const std::string& text, const char* before) {
  const std::regex call(std::string("(?:") + before + R"()\s*((?:L"(?:[^"\\]|\\.)*"\s*)+))");
  const std::regex piece(R"rx(L"((?:[^"\\]|\\.)*)")rx");
  int missing = 0;
  for (std::sregex_iterator m(text.begin(), text.end(), call), end; m != end; ++m) {
    const std::string all = (*m)[1].str();
    std::wstring key;
    for (std::sregex_iterator p(all.begin(), all.end(), piece); p != end; ++p) {
      const std::string s = (*p)[1].str();
      for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) ++i;
        key += static_cast<wchar_t>(static_cast<unsigned char>(s[i]));
      }
    }
    if (key.find(L' ') == std::wstring::npos) continue;  // file names and single technical words
    if (key == L"{0} min" || key == L"{0} h {1} min") continue;  // the same in every language
    if (std::wstring(i18n::T(key.c_str())) == key) {
      std::fwprintf(stderr, L"no translation: %ls\n", key.c_str());
      ++missing;
    }
  }
  return missing;
}

TEST(job_messages_are_translated) {
  i18n::Set(1);  // Spanish: every row has all the languages
  const std::string tasks = Source("tasks.cpp"), branding = Source("branding.cpp");
  CHECK(!tasks.empty() && !branding.empty());
  CHECK_EQ(Missing(tasks, R"(Finish\(pr,|i18n::F\(|i18n::T\()"), 0);
  CHECK_EQ(Missing(branding, R"(SetStatus\(|Result::\w+,)"), 0);
  i18n::Set(i18n::kEnglish);
}

MINITEST_MAIN()
