// Disc sources of hp2-disc-probe: a .iso/.bin image (the launcher's ISO 9660 reader) or an extracted folder. Read only.
#include <algorithm>
#include <filesystem>
#include <fstream>

#include "iso_disc.h"
#include "probe.h"

namespace hp2probe {
namespace {
namespace fs = std::filesystem;

class IsoSource final : public DiscSource {
 public:
  bool List(std::vector<DiscFile>& out) override {
    for (const launcher::IsoEntry& e : img_.Entries())
      if (!e.dir) out.push_back({e.path, e.size});
    return true;
  }
  bool Read(const std::string& path, std::uint64_t offset, std::span<std::uint8_t> data) override {
    const launcher::IsoEntry* e = img_.Find(path);
    if (!e || e->dir || offset > e->size || data.size() > e->size - offset) return false;
    return data.empty() || img_.Read(*e, offset, data.data(), data.size());
  }
  launcher::IsoImage img_;
};

class FolderSource final : public DiscSource {
 public:
  explicit FolderSource(fs::path root) : root_(std::move(root)) {}
  bool List(std::vector<DiscFile>& out) override {
    std::error_code ec;
    fs::recursive_directory_iterator it(root_, fs::directory_options::skip_permission_denied, ec), end;
    if (ec) return false;
    for (; it != end && out.size() < 200000; it.increment(ec)) {
      if (ec) break;
      std::error_code e2;
      if (!it->is_regular_file(e2) || e2) continue;
      const std::uintmax_t size = it->file_size(e2);
      if (e2) continue;
      const std::u8string rel = it->path().lexically_relative(root_).generic_u8string();
      out.push_back({std::string(rel.begin(), rel.end()), static_cast<std::uint64_t>(size)});
    }
    return true;
  }
  bool Read(const std::string& path, std::uint64_t offset, std::span<std::uint8_t> data) override {
    if (path.find("..") != std::string::npos) return false;  // only paths from the listing
    std::ifstream in(root_ / PathFromUtf8(path), std::ios::binary);
    if (!in) return false;
    in.seekg(static_cast<std::streamoff>(offset));
    in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return in.good() || (in.eof() && static_cast<std::size_t>(in.gcount()) == data.size());
  }

 private:
  fs::path root_;
};
}  // namespace

std::unique_ptr<DiscSource> OpenIso(const std::string& isoPath, std::string& error) {
  auto src = std::make_unique<IsoSource>();
  launcher::IsoError e = launcher::IsoError::None;
  if (!src->img_.Open(PathFromUtf8(isoPath), e)) {
    error = e == launcher::IsoError::Unreadable ? "cannot read the image" : e == launcher::IsoError::NotIso ? "not an ISO 9660 image" : "damaged ISO 9660 structure";
    return nullptr;
  }
  return src;
}

std::unique_ptr<DiscSource> OpenFolder(const std::string& folder, std::string& error) {
  std::error_code ec;
  if (!fs::is_directory(PathFromUtf8(folder), ec)) {
    error = "not a folder";
    return nullptr;
  }
  return std::make_unique<FolderSource>(PathFromUtf8(folder));
}

}  // namespace hp2probe
