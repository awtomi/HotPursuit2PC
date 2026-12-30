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

TEST(any_press_stops_the_countdown) {
  using launchflow::IsPress;
  for (const UINT m : {WM_KEYDOWN, WM_SYSKEYDOWN, WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN, WM_XBUTTONDOWN, WM_NCLBUTTONDOWN, WM_MOUSEWHEEL}) CHECK(IsPress(m));
  for (const UINT m : {WM_MOUSEMOVE, WM_TIMER, WM_PAINT, WM_KEYUP, WM_ACTIVATEAPP, WM_SETFOCUS}) CHECK(!IsPress(m));  // (not by itself, nor the key that opened the launcher)
  CHECK(launchflow::OnlyStops(WM_KEYDOWN, 12.5));       // Enter does not start the game it was meant to stop
  CHECK(!launchflow::OnlyStops(WM_KEYDOWN, -1));        // nothing on the screen yet: the key keeps its meaning
  CHECK(!launchflow::OnlyStops(WM_SYSKEYDOWN, 12.5));   // Alt+F4 closes
  CHECK(!launchflow::OnlyStops(WM_LBUTTONDOWN, 12.5));  // a click does what it points at
  const std::string main = Main();
  const auto proc = main.find("LRESULT CALLBACK WndProc("), stop = main.find("launchflow::IsPress(m)", proc);
  CHECK(proc != std::string::npos && stop < main.find("switch (m) {", proc));  // before any message is handled
  CHECK(main.find("if (g.autoStartAt > 0 && anyPress) return CancelAutoStart();") != std::string::npos);  // the controller
}

MINITEST_MAIN()
