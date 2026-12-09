// Desktop shortcut naming and duplicate handling (pure, no shell calls): the installer's desktop icon and the launcher's
// "Desktop Shortcut" button use the same file name, and an older launcher's "Hot Pursuit 2 (PC).lnk" is never deleted or duplicated.
#pragma once

namespace shortcutplan {

inline constexpr const wchar_t* kName = L"Hot Pursuit 2 PC.lnk";         // same as the installer's {autodesktop} icon
inline constexpr const wchar_t* kLegacyName = L"Hot Pursuit 2 (PC).lnk";  // made by launchers before 0.5.5

enum class Action {
  Write,       // create or refresh kName (nothing else is touched)
  KeepLegacy,  // no kName, but the legacy file already points at this exe: no duplicate is made
};

struct Plan {
  Action action = Action::Write;
  bool legacyLeft = false;  // kName is written and an own legacy file stays next to it (reported in the toast)
};

// currentExists: kName is on the desktop. legacyIsOurs: the legacy file exists and points at this exe.
inline Plan Decide(bool currentExists, bool legacyIsOurs) {
  Plan p;
  if (!currentExists && legacyIsOurs) {
    p.action = Action::KeepLegacy;
    return p;
  }
  p.legacyLeft = legacyIsOurs;  // only reachable with currentExists
  return p;
}

}  // namespace shortcutplan
