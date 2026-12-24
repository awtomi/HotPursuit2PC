// One game per data folder (instance_lock.h): the name stays the same however the folder is written, a second holder is refused
// and the folder is free again once the first one lets go. Nothing is written outside the project's scratch folder.
#include "minitest.h"

#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <string>

#include "i18n.h"
#include "instance_lock.h"

namespace fs = std::filesystem;
using instance::MutexName;

namespace {
const fs::path kBase = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "instance-tests";
}

TEST(name_ignores_case_slashes_and_trailing_separators) {
  const std::wstring base = (kBase / "Data").wstring();
  std::wstring upper = base, forward = base;
  for (wchar_t& c : upper) c = static_cast<wchar_t>(std::towupper(c));
  for (wchar_t& c : forward)
    if (c == L'\\') c = L'/';
  const std::wstring name = MutexName(base);
  CHECK(MutexName(upper) == name);
  CHECK(MutexName(forward) == name);
  CHECK(MutexName(base + L"\\") == name);
  CHECK(MutexName(base + L"/") == name);
  CHECK(MutexName(kBase / "other" / ".." / "Data") == name);
  CHECK(MutexName(kBase / "Data2") != name);
  CHECK(name.find(L'\\', 7) == std::wstring::npos);  // only the namespace's backslash
}

TEST(a_relative_folder_is_the_folder_it_names) {
  std::error_code ec;
  fs::create_directories(kBase, ec);
  const fs::path before = fs::current_path();
  fs::current_path(kBase);
  const std::wstring relative = MutexName(L"Data"), dotted = MutexName(L".\\Data\\");
  fs::current_path(before);
  CHECK(relative == MutexName(kBase / "Data"));
  CHECK(dotted == relative);
}

TEST(a_second_holder_is_refused_until_the_first_lets_go) {
  instance::DataLock first, second, elsewhere;
  CHECK(first.Take(kBase / "held"));
  CHECK(!second.Take(kBase / "HELD\\"));
  CHECK(elsewhere.Take(kBase / "free"));
  first.Release();
  CHECK(second.Take(kBase / "held"));
}

TEST(the_message_is_translated) {
  const wchar_t* english = L"The game is already running with this data folder. Close it before starting another one.";
  for (int lang = i18n::kSpanish; lang < i18n::kLangCount; ++lang) {
    i18n::Set(lang);
    CHECK(std::wstring(i18n::T(english)) != english);
  }
  i18n::Set(i18n::kEnglish);
}

MINITEST_MAIN()
