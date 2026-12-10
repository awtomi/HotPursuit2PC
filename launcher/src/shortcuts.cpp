#include "shortcuts.h"

#include <windows.h>
#include <shlobj.h>

#include <cwchar>

#include "shortcut_plan.h"

namespace shortcuts {
namespace {
// Same file name, ignoring case and the kind of slash.
bool SameFile(const std::wstring& a, const std::wstring& b) {
  return _wcsicmp(fs::path(a).lexically_normal().c_str(), fs::path(b).lexically_normal().c_str()) == 0;
}

struct ComInit {
  bool ok;
  ComInit() : ok(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {}
  ~ComInit() {
    if (ok) CoUninitialize();
  }
};

fs::path KnownFolder(const KNOWNFOLDERID& id) {
  PWSTR p = nullptr;
  fs::path out;
  if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) out = p;
  CoTaskMemFree(p);
  return out;
}
}  // namespace

std::vector<fs::path> Candidates(const fs::path& folder) {
  return {folder / shortcutplan::kName, folder / shortcutplan::kLegacyName};
}

std::vector<Change> PlanIcons(const std::vector<Link>& found, const std::wstring& exe, const std::wstring& icon) {
  std::vector<Change> out;
  const std::wstring want = icon.empty() ? exe : icon;
  for (const Link& l : found) {
    if (!SameFile(l.target, exe)) continue;                                   // somebody else's shortcut: never touched
    const bool isDefault = l.icon.empty() || (SameFile(l.icon, exe) && l.index == 0);
    if (icon.empty() ? isDefault : (SameFile(l.icon, want) && l.index == 0)) continue;  // already as wanted
    out.push_back({l.file, want, 0});
  }
  return out;
}

std::vector<fs::path> DefaultFolders() {
  std::vector<fs::path> out;
  if (const wchar_t* e = _wgetenv(L"HP2_SHORTCUT_DIRS"); e && *e) {
    std::wstring s = e;
    for (std::size_t pos = 0; pos <= s.size();) {
      std::size_t end = s.find(L';', pos);
      if (end == std::wstring::npos) end = s.size();
      if (end > pos) out.emplace_back(s.substr(pos, end - pos));
      pos = end + 1;
    }
    return out;
  }
  if (fs::path d = KnownFolder(FOLDERID_Desktop); !d.empty()) out.push_back(d);
  if (fs::path p = KnownFolder(FOLDERID_Programs); !p.empty()) {
    out.push_back(p);
    std::error_code ec;
    if (fs::is_directory(p / L"Hot Pursuit 2 PC", ec)) out.push_back(p / L"Hot Pursuit 2 PC");  // the installer's start menu group
  }
  return out;
}

std::vector<Link> Read(const std::vector<fs::path>& folders) {
  std::vector<Link> out;
  const ComInit com;
  for (const fs::path& folder : folders)
    for (const fs::path& file : Candidates(folder)) {
      std::error_code ec;
      if (!fs::is_regular_file(file, ec)) continue;
      IShellLinkW* sl = nullptr;
      if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) continue;
      IPersistFile* pf = nullptr;
      if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf))) && SUCCEEDED(pf->Load(file.c_str(), STGM_READ))) {
        Link l;
        l.file = file;
        wchar_t target[MAX_PATH] = {}, icon[MAX_PATH] = {};
        if (SUCCEEDED(sl->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH))) l.target = target;
        if (SUCCEEDED(sl->GetIconLocation(icon, MAX_PATH, &l.index))) l.icon = icon;
        out.push_back(std::move(l));
      }
      if (pf) pf->Release();
      sl->Release();
    }
  return out;
}

int Apply(const std::vector<fs::path>& folders, const std::wstring& exe, const std::wstring& icon, bool notify) {
  const std::vector<Change> plan = PlanIcons(Read(folders), exe, icon);
  const ComInit com;
  int done = 0;
  for (const Change& c : plan) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) continue;
    IPersistFile* pf = nullptr;
    // Load (keeps every other property of the link), change the icon only, save in place.
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf))) && SUCCEEDED(pf->Load(c.file.c_str(), STGM_READ)) &&
        SUCCEEDED(sl->SetIconLocation(c.icon.c_str(), c.index)) && SUCCEEDED(pf->Save(c.file.c_str(), TRUE))) {
      ++done;
      if (notify) SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, c.file.c_str(), nullptr);
    }
    if (pf) pf->Release();
    sl->Release();
  }
  if (done && notify) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSHNOWAIT, nullptr, nullptr);  // (the icon cache)
  return done;
}

}  // namespace shortcuts
