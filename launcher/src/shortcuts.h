// The program icon of our own shortcuts (Desktop, Start Menu): the disc-art icon (branding.h, hp2.ico) is set on the shortcuts that
// point at THIS launcher and nowhere else, and put back to the exe's own icon on request. Never creates a shortcut, never touches a
// .lnk that points at another program. The plan is pure (PlanIcons); the shell part (IShellLink / IPersistFile) takes the folders as a
// parameter so tests can use a scratch folder (HP2_SHORTCUT_DIRS replaces the real folders for the launcher itself, for the same reason).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace shortcuts {
namespace fs = std::filesystem;

// What is stored in one shortcut.
struct Link {
  fs::path file;
  std::wstring target;  // the program it starts
  std::wstring icon;    // the icon file ("" = the target's own icon)
  int index = 0;
};

struct Change {
  fs::path file;
  std::wstring icon;
  int index = 0;
};

// The file names we own in `folder`: "Hot Pursuit 2 PC.lnk" and the legacy "Hot Pursuit 2 (PC).lnk" (pure).
std::vector<fs::path> Candidates(const fs::path& folder);

// Which of `found` to rewrite so that their icon becomes `icon` (empty `icon`: the exe's own icon, index 0). Only links whose target is
// `exe` (case-insensitive) and whose icon differs. Pure.
std::vector<Change> PlanIcons(const std::vector<Link>& found, const std::wstring& exe, const std::wstring& icon);

// The folders that can hold our shortcuts: the user's Desktop, Start Menu\Programs and its "Hot Pursuit 2 PC" group folder. When the
// environment variable HP2_SHORTCUT_DIRS is set (';' separated) it replaces them (tests, screenshots).
std::vector<fs::path> DefaultFolders();

// Reads the shortcuts of our names in `folders` (the shell, read only).
std::vector<Link> Read(const std::vector<fs::path>& folders);

// Sets `icon` (hp2.ico) / puts the exe's icon back on our shortcuts in `folders`. Returns how many were rewritten. `notify`: tell the
// shell (SHChangeNotify) so Explorer redraws them.
int Apply(const std::vector<fs::path>& folders, const std::wstring& exe, const std::wstring& icon, bool notify = true);
inline int Restore(const std::vector<fs::path>& folders, const std::wstring& exe, bool notify = true) { return Apply(folders, exe, std::wstring(), notify); }

}  // namespace shortcuts
