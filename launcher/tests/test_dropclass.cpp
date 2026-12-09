// Drop classification (dropclass.h): one folder, one disc image, anything else rejected.
#include "dropclass.h"
#include "minitest.h"

using namespace dropclass;

TEST(nothing_dropped) { CHECK(Classify({}) == Kind::None); }

TEST(single_folder) { CHECK(Classify({{L"D:\\Disc", true}}) == Kind::Folder); }

TEST(image_extensions_any_case) {
  CHECK(Classify({{L"D:\\a\\hp2.iso", false}}) == Kind::Iso);
  CHECK(Classify({{L"D:\\a\\HP2.ISO", false}}) == Kind::Iso);
  CHECK(Classify({{L"x.bin", false}}) == Kind::Iso);
  CHECK(Classify({{L"x.Img", false}}) == Kind::Iso);
}

TEST(other_files_are_unsupported) {
  CHECK(Classify({{L"D:\\a\\readme.txt", false}}) == Kind::Unsupported);
  CHECK(Classify({{L"D:\\a\\noext", false}}) == Kind::Unsupported);
  CHECK(Classify({{L"D:\\a.iso\\file", false}}) == Kind::Unsupported);  // the dot belongs to a folder name
}

TEST(several_items_are_rejected) {
  CHECK(Classify({{L"a.iso", false}, {L"b.iso", false}}) == Kind::Multiple);
  CHECK(Classify({{L"D:\\x", true}, {L"a.iso", false}}) == Kind::Multiple);
}

MINITEST_MAIN()
