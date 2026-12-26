// The disc problem window (disc_message.h): never in a test run, and its text is in every language.
#include <string>

#include "disc_message.h"
#include "i18n.h"
#include "minitest.h"

TEST(shown_to_a_player_only) {
  CHECK(discmessage::Show(nullptr, nullptr, 0.0, 0));
  CHECK(!discmessage::Show("1", nullptr, 0.0, 0));
  CHECK(!discmessage::Show(nullptr, "1", 0.0, 0));
  CHECK(!discmessage::Show(nullptr, nullptr, 5.0, 0));
  CHECK(!discmessage::Show(nullptr, nullptr, 0.0, 600));
}

TEST(text_is_translated) {
  for (int language = 1; language <= 5; ++language) {
    i18n::Set(language);
    CHECK(std::wstring(i18n::T(discmessage::kText)) != discmessage::kText);
  }
  i18n::Set(i18n::kEnglish);
}

MINITEST_MAIN()
