// The port's two changes to the game's autosave.
//
// Autosave on for a new player. The game's own default is off and it then skips saving without a word, so when the card
// holds no save the port turns the game's autosave word on once; the game's screens, prompts and the switch in Options >
// Save/Load work as before. A save that exists is never touched (loading it restores the player's own choice).
// Off with HP2_AUTOSAVE=0 and under the launcher's PlayStation 2 Native Edition profile.
//
// Autosave overwrites without asking (ADR 0048). The game's saver asks "Overwrite existing game settings" whenever a save
// exists, at every autosave too. For the Autosave screen only, the word "a save exists" is cleared between the game writing
// it and reading it: at the Close that ends the saver's look at the card. The game then takes its own first-save path (free
// space, save). Saving by hand in Options still asks. The older save is kept (memcard.h). Any check that fails leaves the game
// as it is. It asks as before with HP2_AUTOSAVE_ASK=1 and under the PlayStation 2 Native Edition profile.
#pragma once
#include <cstdint>
#include <cstring>
#include <cwchar>

namespace autosave {

inline constexpr std::uint32_t kFlagAddress = 0x002FC054;  // the saved settings record 0x002FC050 + 4
inline constexpr char kRecordPath[] = "/BASLUS-20362HP2/BASLUS-20362HP2";

// `env`: HP2_AUTOSAVE (nullptr unset); `profile`: [launcher] profile of launcher.ini.
inline bool Allowed(const char* env, const wchar_t* profile) {
  return !(env && std::strcmp(env, "0") == 0) && !(profile && std::wcscmp(profile, L"ps2") == 0);
}

// The first time in a run that the game opens its save record (the check at start) decides.
class FirstLook {
 public:
  // One card server call (`send`: the command's words; `result`: its reply). True: turn autosave on now.
  bool NoSave(std::uint32_t fn, const std::uint32_t* send, std::size_t words, std::int32_t result) {
    constexpr std::size_t kName = 5;  // the name starts at byte 20
    if (decided_ || ((fn & 0xFF) != 0x02 && (fn & 0xFF) != 0x71) || words <= kName || send[0] != 0 || send[2] != 1) return false;
    if ((words - kName) * 4 < sizeof kRecordPath || std::memcmp(send + kName, kRecordPath, sizeof kRecordPath) != 0) return false;
    decided_ = true;
    return result == -4;  // "not found"
  }

 private:
  bool decided_ = false;
};

inline bool AsksBeforeOverwrite(const char* env, const wchar_t* profile) {  // `env`: HP2_AUTOSAVE_ASK
  return (env && std::strcmp(env, "1") == 0) || (profile && std::wcscmp(profile, L"ps2") == 0);
}

// Words of the game (SLUS-20362): the screens' object pointers (0 while the screen is closed) and the card class.
inline constexpr std::uint32_t kScreen = 0x00331E08;        // Autosave screen: saver at +8 (+12 wrapper, +24 state, +28 mark)
inline constexpr std::uint32_t kManualScreen = 0x00331E00;  // Options > Save/Load: saver at +4 (+20 state)
inline constexpr std::uint32_t kCardVtable = 0x002AD6E8;    // memory card object: +376 its class, +1460 "a save exists"
inline constexpr std::uint32_t kStateCheckDone = 2, kStateQuestion = 7;

// Called after the card server served `fn`. `rd(address)` / `wr(address, value)` move guest words, `inRam(address, bytes)`
// bounds them. True: the word was cleared, so this autosave overwrites without asking.
template <class Read, class Write, class InRam>
bool SkipOverwriteQuestion(std::uint32_t fn, Read rd, Write wr, InRam inRam) {
  if ((fn & 0xFF) != 0x03 && (fn & 0xFF) != 0x72) return false;  // Close
  const std::uint32_t o = rd(kScreen);
  if (!o || (o & 3) || !inRam(o, 64)) return false;
  if (rd(o + 60) != 1 || rd(o + 24) != kStateCheckDone || rd(o + 28) != 1) return false;  // running, state, the saver's mark
  if (rd(o + 12) != o + 32) return false;  // the saver's card wrapper is the screen's own
  const std::uint32_t card = rd(o + 32);
  if (!card || (card & 3) || !inRam(card, 1464) || rd(card + 376) != kCardVtable) return false;
  if (rd(card + 1460) != 1) return false;  // nothing there: a first save
  wr(card + 1460, 0u);
  return true;
}

enum class Question { None, Autosave, Manual };  // which saver is showing the overwrite question (logged)
template <class Read, class InRam>
Question QuestionShown(Read rd, InRam inRam) {
  const auto in = [&](std::uint32_t screen, std::uint32_t state) {
    const std::uint32_t o = rd(screen);
    return o && !(o & 3) && inRam(o, 64) && rd(o + state) == kStateQuestion;
  };
  return in(kScreen, 24) ? Question::Autosave : in(kManualScreen, 20) ? Question::Manual : Question::None;
}

}  // namespace autosave
