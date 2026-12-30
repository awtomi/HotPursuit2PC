// "Go straight to the game" and "close the launcher after the game" (launch_flow.h; used by launcher/src/main.cpp).
#include "launch_flow.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "minitest.h"

namespace {
std::string Main() {
  std::ifstream in(std::filesystem::path(HP2_SOURCE_DIR) / "launcher" / "src" / "main.cpp", std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
}  // namespace

TEST(the_launcher_closes_after_the_game_only_when_nothing_waits) {
  using launchflow::CloseAfterGame;
  CHECK(CloseAfterGame(true, false, false, false));
  CHECK(!CloseAfterGame(false, false, false, false));
  CHECK(!CloseAfterGame(true, true, false, false));   // the game stopped with a problem
  CHECK(!CloseAfterGame(true, false, true, false));   // the update prompt opened while the game ran
  CHECK(!CloseAfterGame(true, false, false, true));   // an update is downloading, or waits for the game to end
  CHECK(Main().find("if (launchflow::CloseAfterGame(g.cfg.afterGame == 1, !g.problem.empty(), g.prompt, g.updInstalling)) {") != std::string::npos);
}

MINITEST_MAIN()
