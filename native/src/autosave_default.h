// Autosave on for a new player. The game's own default is off and it then skips saving without a word, so when the card
// holds no save the port turns the game's autosave word on once; the game's screens, prompts and the switch in Options >
// Save/Load work as before. A save that exists is never touched (loading it restores the player's own choice).
// Off with HP2_AUTOSAVE=0 and under the launcher's PlayStation 2 Native Edition profile.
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

}  // namespace autosave
