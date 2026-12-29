// Which game logos of a generated HD pack are not the 4x ones yet (logo_art.h), for the launcher's "Improve textures" (hd_improve.h).
// The rule is hp2-texup's own (needsWork): a logo is made again when its file is gone, or its quality record is of another class than
// today's. A file without a record is the player's and is kept, so it is not counted; nor is a logo whose original the disc lacks.
#pragma once

#include "hd_quality.h"
#include "logo_art.h"
#include "logo_geom.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>

namespace texup {

inline std::uint32_t CountOldLogos(const std::filesystem::path& originalsDir, const std::filesystem::path& replaceDir) {
  const hdquality::Map m = hdquality::LoadFile(replaceDir / L".quality");
  std::uint32_t n = 0;
  std::error_code ec;
  for (const LogoArt& l : kLogoArt) {
    const std::string key = l.key;
    const std::wstring file = std::wstring(key.begin(), key.end()) + L".png";
    if (!std::filesystem::is_regular_file(originalsDir / file, ec)) continue;
    if (!std::filesystem::is_regular_file(replaceDir / file, ec)) {  // (a stopped run moved the old one aside)
      ++n;
      continue;
    }
    const hdquality::Entry* e = hdquality::Find(m, key);
    if (!e || e->cls == kLogoClass) continue;
    // A menu logo written beside a loading logo the model failed on stays of the class before (texup_main.cpp): the failed loading
    // logo is an ordinary weak texture, and counting the menu one as well would keep the offer up while the model keeps failing.
    if (e->cls == kLogoClassBefore) {
      const hdquality::Entry* loading = hdquality::Find(m, logogeom::LoadingKeyOf(key));
      if (loading && loading->cls == kLogoClass && (loading->result == "missing" || loading->result == "rejected")) continue;
    }
    ++n;
  }
  return n;
}

}  // namespace texup
