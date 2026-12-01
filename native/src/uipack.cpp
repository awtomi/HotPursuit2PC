#include "uipack.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <unordered_set>
#include <utility>

namespace fs = std::filesystem;

namespace uipack {
namespace {

// ---- a small strict JSON reader (objects, arrays, strings, integers, true/false/null; no duplicate keys, no trailing text) ----
struct Json {
  enum class Kind { Null, Bool, Number, String, Array, Object } kind = Kind::Null;
  bool b = false;
  std::int64_t n = 0;
  std::string s;
  std::vector<Json> a;
  std::vector<std::pair<std::string, Json>> o;
  const Json* Find(std::string_view key) const {
    for (const auto& kv : o) if (kv.first == key) return &kv.second;
    return nullptr;
  }
};

class Reader {
 public:
  explicit Reader(std::string_view t) : t_(t) {}
  bool Parse(Json& out, std::string& err) {
    if (!Value(out, 0) || (Ws(), p_ != t_.size() && Fail("unexpected text after the JSON value"))) {
      err = err_;
      return false;
    }
    return true;
  }

 private:
  bool Fail(const char* m) {
    if (err_.empty()) err_ = std::string("manifest.json: ") + m;
    return false;
  }
  void Ws() {
    while (p_ < t_.size() && (t_[p_] == ' ' || t_[p_] == '\t' || t_[p_] == '\r' || t_[p_] == '\n')) ++p_;
  }
  bool Lit(std::string_view w) {
    if (t_.substr(p_, w.size()) != w) return false;
    p_ += w.size();
    return true;
  }
  bool Value(Json& v, int depth) {
    if (depth > 16) return Fail("nested too deeply");
    if (++nodes_ > kMaxJsonNodes) return Fail("too many JSON values");
    Ws();
    if (p_ >= t_.size()) return Fail("unexpected end");
    const char c = t_[p_];
    if (c == '{') return Object(v, depth);
    if (c == '[') return Array(v, depth);
    if (c == '"') {
      v.kind = Json::Kind::String;
      return String(v.s);
    }
    if (c == '-' || (c >= '0' && c <= '9')) return Number(v);
    if (Lit("true")) { v.kind = Json::Kind::Bool; v.b = true; return true; }
    if (Lit("false")) { v.kind = Json::Kind::Bool; v.b = false; return true; }
    if (Lit("null")) { v.kind = Json::Kind::Null; return true; }
    return Fail("invalid value");
  }
  bool Number(Json& v) {
    const std::size_t start = p_;
    if (t_[p_] == '-') ++p_;
    const std::size_t digits = p_;
    while (p_ < t_.size() && t_[p_] >= '0' && t_[p_] <= '9') ++p_;
    if (p_ == digits || p_ - digits > 15) return Fail("invalid or too long number");
    if (t_[digits] == '0' && p_ - digits > 1) return Fail("leading zero in number");
    if (p_ < t_.size() && (t_[p_] == '.' || t_[p_] == 'e' || t_[p_] == 'E')) return Fail("only integers are allowed");
    v.kind = Json::Kind::Number;
    v.n = std::stoll(std::string(t_.substr(start, p_ - start)));
    return true;
  }
  bool Hex4(unsigned& u) {
    if (p_ + 4 > t_.size()) return Fail("bad \\u escape");
    u = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = t_[p_++];
      u <<= 4;
      if (c >= '0' && c <= '9') u |= static_cast<unsigned>(c - '0');
      else if (c >= 'a' && c <= 'f') u |= static_cast<unsigned>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') u |= static_cast<unsigned>(c - 'A' + 10);
      else return Fail("bad \\u escape");
    }
    return true;
  }
  bool String(std::string& out) {
    ++p_;  // opening quote
    out.clear();
    while (p_ < t_.size()) {
      const unsigned char c = static_cast<unsigned char>(t_[p_++]);
      if (c == '"') return true;
      if (c < 0x20) return Fail("control character in string");
      if (c != '\\') {
        out.push_back(static_cast<char>(c));
        continue;
      }
      if (p_ >= t_.size()) break;
      const char e = t_[p_++];
      switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          unsigned u = 0;
          if (!Hex4(u)) return false;
          if (u >= 0xD800 && u <= 0xDFFF) return Fail("surrogate escapes are not accepted");
          if (u < 0x80) out.push_back(static_cast<char>(u));
          else if (u < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (u >> 6)));
            out.push_back(static_cast<char>(0x80 | (u & 0x3F)));
          } else {
            out.push_back(static_cast<char>(0xE0 | (u >> 12)));
            out.push_back(static_cast<char>(0x80 | ((u >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (u & 0x3F)));
          }
          break;
        }
        default: return Fail("bad escape");
      }
    }
    return Fail("unterminated string");
  }
  bool Array(Json& v, int depth) {
    v.kind = Json::Kind::Array;
    ++p_;
    Ws();
    if (p_ < t_.size() && t_[p_] == ']') { ++p_; return true; }
    for (;;) {
      Json e;
      if (!Value(e, depth + 1)) return false;
      v.a.push_back(std::move(e));
      if (v.a.size() > kMaxReplacements) return Fail("array too long");
      Ws();
      if (p_ < t_.size() && t_[p_] == ',') { ++p_; continue; }
      if (p_ < t_.size() && t_[p_] == ']') { ++p_; return true; }
      return Fail("expected , or ]");
    }
  }
  bool Object(Json& v, int depth) {
    v.kind = Json::Kind::Object;
    ++p_;
    Ws();
    if (p_ < t_.size() && t_[p_] == '}') { ++p_; return true; }
    for (;;) {
      Ws();
      if (p_ >= t_.size() || t_[p_] != '"') return Fail("expected a key");
      std::string key;
      if (!String(key)) return false;
      if (v.o.size() >= kMaxObjectMembers) return Fail("too many members in an object");
      if (v.Find(key)) return Fail("duplicate key");  // bounded: at most kMaxObjectMembers^2/2 comparisons per object
      Ws();
      if (p_ >= t_.size() || t_[p_] != ':') return Fail("expected :");
      ++p_;
      Json e;
      if (!Value(e, depth + 1)) return false;
      v.o.emplace_back(std::move(key), std::move(e));
      Ws();
      if (p_ < t_.size() && t_[p_] == ',') { ++p_; continue; }
      if (p_ < t_.size() && t_[p_] == '}') { ++p_; return true; }
      return Fail("expected , or }");
    }
  }
  std::string_view t_;
  std::size_t p_ = 0;
  std::size_t nodes_ = 0;
  std::string err_;
};

// ---- field helpers ----
// Strict: every key of `o` must be one of `allowed` (aligned with additionalProperties:false in the schema).
bool OnlyKeys(const Json& o, std::initializer_list<const char*> allowed, const char* where, std::string& err) {
  for (const auto& kv : o.o) {
    bool known = false;
    for (const char* k : allowed) known = known || kv.first == k;
    if (!known) {
      std::string shown = kv.first.substr(0, 40);
      for (char& c : shown) if (static_cast<unsigned char>(c) < 0x20) c = '?';
      err = std::string("unknown key \"") + shown + "\" in " + where;
      return false;
    }
  }
  return true;
}

bool Str(const Json& o, const char* key, std::size_t maxLen, std::string& out, std::string& err, bool required = true) {
  const Json* j = o.Find(key);
  if (!j) {
    if (required) err = std::string("missing \"") + key + "\"";
    return !required;
  }
  if (j->kind != Json::Kind::String || j->s.empty() || j->s.size() > maxLen) {
    err = std::string("\"") + key + "\" must be a non-empty string of at most " + std::to_string(maxLen) + " bytes";
    return false;
  }
  for (const char c : j->s) {
    if (static_cast<unsigned char>(c) < 0x20) {
      err = std::string("\"") + key + "\" has a control character";
      return false;
    }
  }
  out = j->s;
  return true;
}

bool IdIsValid(const std::string& id) {
  if (id.empty() || id.size() > 64) return false;
  for (std::size_t i = 0; i < id.size(); ++i) {
    const char c = id[i];
    const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (!(alnum || (i > 0 && (c == '.' || c == '_' || c == '-')))) return false;
  }
  return true;
}

bool IsHex64(const std::string& s) {
  return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool ReadRange(const Json& root, const char* key, Range& r, std::string& err) {
  const Json* c = root.Find("compatibility");
  const Json* j = c && c->kind == Json::Kind::Object ? c->Find(key) : nullptr;
  if (!j || j->kind != Json::Kind::Object) {
    err = std::string("missing compatibility.") + key;
    return false;
  }
  std::string mn, mx;
  if (!OnlyKeys(*j, {"min", "max"}, (std::string("compatibility.") + key).c_str(), err)) return false;
  if (!Str(*j, "min", 32, mn, err) || !ParseVersion(mn, r.min)) {
    if (err.empty()) err = std::string("compatibility.") + key + ".min is not a x.y.z version";
    return false;
  }
  if (j->Find("max")) {
    if (!Str(*j, "max", 32, mx, err) || !ParseVersion(mx, r.max)) {
      if (err.empty()) err = std::string("compatibility.") + key + ".max is not a x.y.z version";
      return false;
    }
    r.hasMax = true;
    if (Compare(r.min, r.max) > 0) {
      err = std::string("compatibility.") + key + ": min is above max";
      return false;
    }
  }
  return true;
}

bool InRange(const Range& r, const Version& v) { return Compare(v, r.min) >= 0 && (!r.hasMax || Compare(v, r.max) <= 0); }

std::string VersionText(const Version& v) { return std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch); }

// Windows treats CON, PRN, AUX, NUL, COM1-9, LPT1-9 (and the superscript-digit forms) as devices in any folder, with any extension
// ("con.png", "COM1.tar.png"), and ignores trailing spaces before the dot. Also CONIN$/CONOUT$.
bool IsReservedDeviceName(std::string_view seg) {
  const std::size_t dot = seg.find('.');
  std::string stem(seg.substr(0, dot));
  while (!stem.empty() && stem.back() == ' ') stem.pop_back();
  std::transform(stem.begin(), stem.end(), stem.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || stem == "conin$" || stem == "conout$") return true;
  if (stem.size() == 4 && (stem.compare(0, 3, "com") == 0 || stem.compare(0, 3, "lpt") == 0) && stem[3] >= '0' && stem[3] <= '9')
    return true;  // COM0/LPT0 are rejected too (stricter than needed, harmless)
  if (stem.size() == 5 && (stem.compare(0, 3, "com") == 0 || stem.compare(0, 3, "lpt") == 0) && stem[3] == '\xC2' &&
      (stem[4] == '\xB9' || stem[4] == '\xB2' || stem[4] == '\xB3'))
    return true;
  return false;
}

}  // namespace

bool ParseVersion(std::string_view text, Version& out) {
  int parts[3] = {0, 0, 0};
  int idx = 0;
  std::size_t digits = 0;
  for (std::size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == '.') {
      if (digits == 0 || idx > 2) return false;
      ++idx;
      digits = 0;
      continue;
    }
    if (text[i] < '0' || text[i] > '9' || ++digits > 4) return false;
    parts[idx] = parts[idx] * 10 + (text[i] - '0');
  }
  if (idx != 3) return false;
  out = {parts[0], parts[1], parts[2]};
  return true;
}

int Compare(const Version& a, const Version& b) {
  if (a.major != b.major) return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
  return a.patch == b.patch ? 0 : a.patch < b.patch ? -1 : 1;
}

bool PathIsSafe(std::string_view rel) {
  if (rel.empty() || rel.size() > 240 || rel.front() == '/' || rel.back() == '/') return false;
  for (const char c : rel) {
    if (static_cast<unsigned char>(c) < 0x20 || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false;
  }
  std::size_t start = 0;
  while (start <= rel.size()) {
    std::size_t end = rel.find('/', start);
    if (end == std::string_view::npos) end = rel.size();
    const std::string_view seg = rel.substr(start, end - start);
    if (seg.empty() || seg == "." || seg == ".." || seg.back() == '.' || seg.back() == ' ') return false;
    if (IsReservedDeviceName(seg)) return false;
    start = end + 1;
  }
  const std::size_t dot = rel.rfind('.');
  if (dot == std::string_view::npos) return false;
  std::string ext(rel.substr(dot + 1));
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return ext == "png" || ext == "dds" || ext == "ttf" || ext == "otf";
}

bool ParseManifest(std::string_view json, Manifest& out, std::string& error) {
  out = Manifest{};
  error.clear();
  if (json.size() > kMaxManifestBytes) {
    error = "manifest.json is too large";
    return false;
  }
  if (json.size() >= 3 && json.substr(0, 3) == "\xEF\xBB\xBF") json.remove_prefix(3);
  Json root;
  if (!Reader(json).Parse(root, error)) return false;
  if (root.kind != Json::Kind::Object) {
    error = "manifest.json must be an object";
    return false;
  }
  Manifest m;
  if (!OnlyKeys(root, {"format", "id", "name", "version", "author", "license", "compatibility", "art"}, "manifest", error)) return false;
  if (const Json* comp = root.Find("compatibility"); comp && comp->kind == Json::Kind::Object &&
                                                     !OnlyKeys(*comp, {"game", "launcher"}, "compatibility", error))
    return false;
  const Json* fmt = root.Find("format");
  if (!fmt || fmt->kind != Json::Kind::Number || fmt->n != 1) {
    error = "\"format\" must be 1";
    return false;
  }
  Version v;
  if (!Str(root, "id", 64, m.id, error) || !Str(root, "name", 80, m.name, error) || !Str(root, "version", 32, m.version, error) ||
      !Str(root, "author", 80, m.author, error) || !Str(root, "license", 80, m.license, error))
    return false;
  if (!IdIsValid(m.id)) {
    error = "\"id\" must be lowercase letters, digits, '.', '_' or '-'";
    return false;
  }
  if (!ParseVersion(m.version, v)) {
    error = "\"version\" is not a x.y.z version";
    return false;
  }
  if (!ReadRange(root, "game", m.game, error) || !ReadRange(root, "launcher", m.launcher, error)) return false;
  const Json* art = root.Find("art");
  if (!art || art->kind != Json::Kind::Array || art->a.empty()) {
    error = "\"art\" must be a non-empty list";
    return false;
  }
  std::unordered_set<std::string> seen;
  for (const Json& e : art->a) {
    if (e.kind != Json::Kind::Object) {
      error = "every art entry must be an object";
      return false;
    }
    Replacement r;
    if (!OnlyKeys(e, {"path", "sha256", "size", "scale"}, "an art entry", error)) return false;
    if (!Str(e, "path", 240, r.path, error) || !Str(e, "sha256", 64, r.sha256, error)) return false;
    if (!PathIsSafe(r.path)) {
      error = "unsafe art path: " + r.path;
      return false;
    }
    if (!IsHex64(r.sha256)) {
      error = "sha256 must be 64 lowercase hex digits: " + r.path;
      return false;
    }
    const Json* size = e.Find("size");
    const Json* scale = e.Find("scale");
    if (!size || size->kind != Json::Kind::Number || size->n <= 0 || static_cast<std::uint64_t>(size->n) > kMaxFileBytes) {
      error = "bad \"size\": " + r.path;
      return false;
    }
    if (!scale || scale->kind != Json::Kind::Number || scale->n < 1 || scale->n > 16) {
      error = "\"scale\" must be 1..16: " + r.path;
      return false;
    }
    r.size = static_cast<std::uint64_t>(size->n);
    r.scale = static_cast<int>(scale->n);
    std::string lower = r.path;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!seen.insert(std::move(lower)).second) {
      error = "duplicate art path: " + r.path;
      return false;
    }
    m.art.push_back(std::move(r));
  }
  out = std::move(m);
  return true;
}

bool IsCompatible(const Manifest& m, const Version& game, const Version& launcher, std::string& error) {
  if (!InRange(m.game, game)) {
    error = "pack does not support game version " + VersionText(game);
    return false;
  }
  if (!InRange(m.launcher, launcher)) {
    error = "pack does not support launcher version " + VersionText(launcher);
    return false;
  }
  return true;
}

bool Sha256File(const fs::path& file, std::string& hexLower) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE h = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
  bool ok = BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) >= 0;
  std::array<char, 65536> buf;
  while (ok && in) {
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const std::streamsize got = in.gcount();
    if (got > 0) ok = BCryptHashData(h, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(got), 0) >= 0;
  }
  ok = ok && in.eof();
  UCHAR digest[32] = {};
  ok = ok && BCryptFinishHash(h, digest, sizeof digest, 0) >= 0;
  if (h) BCryptDestroyHash(h);
  BCryptCloseAlgorithmProvider(alg, 0);
  if (!ok) return false;
  static const char* kHex = "0123456789abcdef";
  hexLower.clear();
  for (const UCHAR b : digest) {
    hexLower.push_back(kHex[b >> 4]);
    hexLower.push_back(kHex[b & 15]);
  }
  return true;
}

bool Sha256Bytes(const void* data, std::size_t size, std::string& hexLower) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE h = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
  bool ok = BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) >= 0;
  const UCHAR* p = static_cast<const UCHAR*>(data);
  while (ok && size > 0) {
    const ULONG n = static_cast<ULONG>(std::min<std::size_t>(size, 1u << 24));
    ok = BCryptHashData(h, const_cast<PUCHAR>(p), n, 0) >= 0;
    p += n;
    size -= n;
  }
  UCHAR digest[32] = {};
  ok = ok && BCryptFinishHash(h, digest, sizeof digest, 0) >= 0;
  if (h) BCryptDestroyHash(h);
  BCryptCloseAlgorithmProvider(alg, 0);
  if (!ok) return false;
  static const char* kHex = "0123456789abcdef";
  hexLower.clear();
  for (const UCHAR b : digest) {
    hexLower.push_back(kHex[b >> 4]);
    hexLower.push_back(kHex[b & 15]);
  }
  return true;
}

bool LoadVerified(const fs::path& file, std::uint64_t size, const std::string& sha256, std::vector<std::uint8_t>& bytes, std::string& error) {
  bytes.clear();
  error.clear();
  if (size == 0 || size > kMaxFileBytes || !IsHex64(sha256)) {
    error = "bad size or SHA-256 expectation";
    return false;
  }
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(file, ec)) || ec) {
    error = "not a plain file";
    return false;
  }
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    error = "cannot open";
    return false;
  }
  std::vector<std::uint8_t> buf(static_cast<std::size_t>(size) + 1);  // one extra byte: detects a file that grew since Validate
  in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
  if (static_cast<std::uint64_t>(in.gcount()) != size) {
    error = "size differs from the manifest";
    return false;
  }
  buf.resize(static_cast<std::size_t>(size));
  std::string hex;
  if (!Sha256Bytes(buf.data(), buf.size(), hex) || hex != sha256) {
    error = "SHA-256 differs from the manifest";
    return false;
  }
  bytes = std::move(buf);
  return true;
}

bool Validate(const fs::path& dir, const Version& game, const Version& launcher, Manifest& out, std::string& error) {
  out = Manifest{};
  error.clear();
  std::error_code ec;
  const fs::path manifestPath = dir / "manifest.json";
  if (!fs::is_regular_file(manifestPath, ec) || fs::file_size(manifestPath, ec) > kMaxManifestBytes) {
    error = "manifest.json not found or too large";
    return false;
  }
  std::string text;
  {
    std::ifstream in(manifestPath, std::ios::binary);
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  Manifest m;
  if (!ParseManifest(text, m, error) || !IsCompatible(m, game, launcher, error)) return false;
  const fs::path root = fs::weakly_canonical(dir, ec);
  if (ec) {
    error = "pack folder cannot be resolved";
    return false;
  }
  // First pass: every file exists, is a plain file under the pack folder, and has the declared size. Hashing comes second so a
  // cheap failure never costs a full read.
  std::vector<fs::path> files;
  for (const Replacement& r : m.art) {
    const fs::path p = dir / fs::path(r.path);
    const fs::file_status ls = fs::symlink_status(p, ec);
    if (ec || !fs::is_regular_file(ls)) {
      error = "missing file (or not a plain file): " + r.path;
      return false;
    }
    const fs::path real = fs::weakly_canonical(p, ec);
    const auto rel = ec ? fs::path() : real.lexically_relative(root);
    if (ec || rel.empty() || rel.is_absolute() || *rel.begin() == "..") {
      error = "path leaves the pack folder: " + r.path;
      return false;
    }
    const std::uintmax_t sz = fs::file_size(p, ec);
    if (ec || sz != r.size) {
      error = "size differs from the manifest: " + r.path;
      return false;
    }
    files.push_back(p);
  }
  for (std::size_t i = 0; i < files.size(); ++i) {
    std::string hex;
    if (!Sha256File(files[i], hex)) {
      error = "cannot read: " + m.art[i].path;
      return false;
    }
    if (hex != m.art[i].sha256) {
      error = "SHA-256 differs from the manifest: " + m.art[i].path;
      return false;
    }
  }
  out = std::move(m);
  return true;
}

}  // namespace uipack
