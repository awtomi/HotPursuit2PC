#include "updater.h"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <utility>
#include <vector>

namespace update {
namespace {

// ---- a small JSON reader (objects, arrays, strings, numbers, true/false/null) ----
struct Json {
  enum class T { Null, Bool, Num, Str, Arr, Obj } t = T::Null;
  bool b = false;
  double num = 0;
  std::string s;
  std::vector<Json> arr;
  std::vector<std::pair<std::string, Json>> obj;
  const Json* Get(std::string_view k) const {
    if (t != T::Obj) return nullptr;
    for (const auto& kv : obj)
      if (kv.first == k) return &kv.second;
    return nullptr;
  }
  std::string Str(std::string_view k) const {
    const Json* v = Get(k);
    return v && v->t == T::Str ? v->s : std::string();
  }
  bool Bool(std::string_view k) const {
    const Json* v = Get(k);
    return v && v->t == T::Bool && v->b;
  }
};

class Reader {
 public:
  explicit Reader(std::string_view s) : s_(s) {}
  bool Parse(Json& out) {
    if (!Value(out, 0)) return false;
    Space();
    return i_ == s_.size();
  }

 private:
  std::string_view s_;
  std::size_t i_ = 0;
  void Space() {
    while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\r' || s_[i_] == '\n')) ++i_;
  }
  bool Lit(const char* w) {
    const std::size_t n = std::char_traits<char>::length(w);
    if (s_.compare(i_, n, w) != 0) return false;
    i_ += n;
    return true;
  }
  static void Utf8(std::string& o, unsigned c) {
    if (c < 0x80) o += static_cast<char>(c);
    else if (c < 0x800) { o += static_cast<char>(0xC0 | (c >> 6)); o += static_cast<char>(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { o += static_cast<char>(0xE0 | (c >> 12)); o += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); o += static_cast<char>(0x80 | (c & 0x3F)); }
    else { o += static_cast<char>(0xF0 | (c >> 18)); o += static_cast<char>(0x80 | ((c >> 12) & 0x3F)); o += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); o += static_cast<char>(0x80 | (c & 0x3F)); }
  }
  bool Hex4(unsigned& v) {
    if (i_ + 4 > s_.size()) return false;
    v = 0;
    for (int k = 0; k < 4; ++k) {
      const char c = s_[i_++];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
      else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
      else return false;
    }
    return true;
  }
  bool String(std::string& o) {
    if (i_ >= s_.size() || s_[i_] != '"') return false;
    ++i_;
    while (i_ < s_.size()) {
      const char c = s_[i_++];
      if (c == '"') return true;
      if (c != '\\') { o += c; continue; }
      if (i_ >= s_.size()) return false;
      const char e = s_[i_++];
      switch (e) {
        case '"': o += '"'; break;
        case '\\': o += '\\'; break;
        case '/': o += '/'; break;
        case 'b': o += '\b'; break;
        case 'f': o += '\f'; break;
        case 'n': o += '\n'; break;
        case 'r': o += '\r'; break;
        case 't': o += '\t'; break;
        case 'u': {
          unsigned u = 0;
          if (!Hex4(u)) return false;
          if (u >= 0xD800 && u < 0xDC00 && i_ + 1 < s_.size() && s_[i_] == '\\' && s_[i_ + 1] == 'u') {
            i_ += 2;
            unsigned lo = 0;
            if (!Hex4(lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
            u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
          }
          Utf8(o, u);
          break;
        }
        default: return false;
      }
    }
    return false;
  }
  bool Value(Json& v, int depth) {
    if (depth > 32) return false;
    Space();
    if (i_ >= s_.size()) return false;
    const char c = s_[i_];
    if (c == '{') {
      ++i_;
      v.t = Json::T::Obj;
      Space();
      if (i_ < s_.size() && s_[i_] == '}') { ++i_; return true; }
      for (;;) {
        Space();
        std::string k;
        if (!String(k)) return false;
        Space();
        if (i_ >= s_.size() || s_[i_++] != ':') return false;
        Json child;
        if (!Value(child, depth + 1)) return false;
        v.obj.emplace_back(std::move(k), std::move(child));
        Space();
        if (i_ >= s_.size()) return false;
        if (s_[i_] == ',') { ++i_; continue; }
        if (s_[i_] == '}') { ++i_; return true; }
        return false;
      }
    }
    if (c == '[') {
      ++i_;
      v.t = Json::T::Arr;
      Space();
      if (i_ < s_.size() && s_[i_] == ']') { ++i_; return true; }
      for (;;) {
        Json child;
        if (!Value(child, depth + 1)) return false;
        v.arr.push_back(std::move(child));
        Space();
        if (i_ >= s_.size()) return false;
        if (s_[i_] == ',') { ++i_; continue; }
        if (s_[i_] == ']') { ++i_; return true; }
        return false;
      }
    }
    if (c == '"') { v.t = Json::T::Str; return String(v.s); }
    if (Lit("true")) { v.t = Json::T::Bool; v.b = true; return true; }
    if (Lit("false")) { v.t = Json::T::Bool; return true; }
    if (Lit("null")) return true;
    const std::size_t start = i_;
    while (i_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[i_])) || s_[i_] == '-' || s_[i_] == '+' || s_[i_] == '.' || s_[i_] == 'e' || s_[i_] == 'E')) ++i_;
    if (i_ == start) return false;
    v.t = Json::T::Num;
    v.num = std::strtod(std::string(s_.substr(start, i_ - start)).c_str(), nullptr);
    return true;
  }
};

bool IsHex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

// A run of exactly 64 hex digits inside `line` (not part of a longer run); lower-cased. "" when none.
std::string Find64Hex(std::string_view line) {
  std::size_t i = 0;
  while (i < line.size()) {
    if (!IsHex(line[i])) { ++i; continue; }
    std::size_t j = i;
    while (j < line.size() && IsHex(line[j])) ++j;
    if (j - i == 64) {
      std::string h(line.substr(i, 64));
      std::transform(h.begin(), h.end(), h.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
      return h;
    }
    i = j;
  }
  return {};
}

bool EndsWith(const std::string& s, const char* suffix) {
  const std::size_t n = std::char_traits<char>::length(suffix);
  if (s.size() < n) return false;
  for (std::size_t k = 0; k < n; ++k)
    if (std::tolower(static_cast<unsigned char>(s[s.size() - n + k])) != suffix[k]) return false;
  return true;
}

std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<std::size_t>(std::max(n, 0)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

std::string Win32Text(const char* what) {
  char b[96];
  std::snprintf(b, sizeof b, "%s (error %lu)", what, GetLastError());
  return b;
}

struct Handle {
  HINTERNET h = nullptr;
  Handle() = default;
  explicit Handle(HINTERNET x) : h(x) {}
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  ~Handle() { if (h) WinHttpCloseHandle(h); }
};

// One GET on `url` (https only). Streams the body to `sink` (return false to stop); status must be 200.
bool Get(const std::wstring& host, const std::wstring& path, INTERNET_PORT port, const wchar_t* accept, bool redirects,
         const std::function<bool(const char*, std::size_t, std::uint64_t total)>& sink, const std::atomic<bool>* cancel, std::string& error) {
  Handle session(WinHttpOpen(L"HotPursuit2PC-Launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
  if (!session.h) { error = Win32Text("WinHttpOpen"); return false; }
  WinHttpSetTimeouts(session.h, 10000, 10000, 10000, 10000);
  Handle connect(WinHttpConnect(session.h, host.c_str(), port, 0));
  if (!connect.h) { error = Win32Text("WinHttpConnect"); return false; }
  const wchar_t* types[] = {accept, nullptr};
  Handle req(WinHttpOpenRequest(connect.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, types, WINHTTP_FLAG_SECURE));
  if (!req.h) { error = Win32Text("WinHttpOpenRequest"); return false; }
  if (redirects) {  // (default policy: https -> http is still refused)
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(req.h, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
  }
  if (!WinHttpSendRequest(req.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(req.h, nullptr)) {
    error = Win32Text("request failed");
    return false;
  }
  DWORD status = 0, sz = sizeof status;
  WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
  if (status != 200) { error = "HTTP " + std::to_string(status); return false; }
  std::uint64_t total = 0;
  wchar_t len[32] = {};
  sz = sizeof len;
  if (WinHttpQueryHeaders(req.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, len, &sz, WINHTTP_NO_HEADER_INDEX)) total = _wcstoui64(len, nullptr, 10);
  std::vector<char> buf(64 * 1024);
  for (;;) {
    if (cancel && cancel->load()) { error = "cancelled"; return false; }
    DWORD got = 0;
    if (!WinHttpReadData(req.h, buf.data(), static_cast<DWORD>(buf.size()), &got)) { error = Win32Text("read failed"); return false; }
    if (got == 0) return true;
    if (!sink(buf.data(), got, total)) { error = "write failed"; return false; }
  }
}

}  // namespace

// ---- versions ----
bool ParseVersion(std::string_view text, Version& out) {
  std::size_t i = 0;
  while (i < text.size() && (text[i] == 'v' || text[i] == 'V' || text[i] == ' ')) ++i;
  int parts[3] = {0, 0, 0};
  int n = 0;
  while (n < 3) {
    if (i >= text.size() || !std::isdigit(static_cast<unsigned char>(text[i]))) break;
    long v = 0;
    while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) {
      v = std::min(v * 10 + (text[i] - '0'), 1000000L);
      ++i;
    }
    parts[n++] = static_cast<int>(v);
    if (i < text.size() && text[i] == '.' && n < 3) ++i;
    else break;
  }
  if (n == 0) return false;
  out = {};
  out.major = parts[0];
  out.minor = parts[1];
  out.patch = parts[2];
  out.pre = i < text.size() && text[i] == '-';
  constexpr std::string_view kNightly = "-nightly.";
  if (out.pre && text.substr(i, kNightly.size()) == kNightly)
    for (std::size_t j = i + kNightly.size(); j < text.size() && std::isdigit(static_cast<unsigned char>(text[j])); ++j)
      out.nightly = static_cast<int>(std::min(out.nightly * 10L + (text[j] - '0'), 1000000L));
  return true;
}

int Compare(const Version& a, const Version& b) {
  if (a.major != b.major) return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
  if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
  if (a.pre != b.pre) return a.pre ? -1 : 1;
  if (a.nightly != b.nightly) return a.nightly < b.nightly ? -1 : 1;
  return 0;
}

bool IsNewer(std::string_view latestTag, std::string_view current) {
  Version a, b;
  return ParseVersion(latestTag, a) && ParseVersion(current, b) && Compare(a, b) > 0;
}

namespace {
bool FromJson(const Json& root, Release& out, std::string& error, bool installed) {
  if (root.t != Json::T::Obj) { error = "The answer is not valid JSON."; return false; }
  Release r;
  r.tag = root.Str("tag_name");
  r.notes = root.Str("body");
  r.draft = root.Bool("draft");
  r.prerelease = root.Bool("prerelease");
  Version v;
  if (r.tag.empty() || !ParseVersion(r.tag, v)) { error = "The release has no version tag."; return false; }
  if (r.draft) { error = "The release is a draft."; return false; }
  const Json* assets = root.Get("assets");
  const Json *setup = nullptr, *zip = nullptr;
  if (assets && assets->t == Json::T::Arr)
    for (const Json& a : assets->arr) {
      const std::string n = a.Str("name");
      if (!setup && EndsWith(n, "-setup.exe")) setup = &a;
      if (!zip && EndsWith(n, "-win64.zip")) zip = &a;
    }
  // A portable copy updates with the zip (the setup would make a second, installed copy with none of its saves).
  const Json* pick = installed ? (setup ? setup : zip) : (zip ? zip : setup);
  if (!pick) { error = "The release has no installer or zip."; return false; }
  r.name = pick->Str("name");
  r.url = pick->Str("browser_download_url");
  if (r.url.rfind("https://", 0) != 0) { error = "The download address is not https."; return false; }
  if (const Json* sz = pick->Get("size"); sz && sz->t == Json::T::Num && sz->num > 0) r.size = static_cast<std::uint64_t>(sz->num);
  const std::string digest = pick->Str("digest");
  if (digest.rfind("sha256:", 0) == 0) r.sha256 = Find64Hex(digest.substr(7));
  if (r.sha256.empty()) {  // the release notes' line that names the asset
    std::size_t pos = 0;
    while (pos < r.notes.size()) {
      std::size_t eol = r.notes.find('\n', pos);
      if (eol == std::string::npos) eol = r.notes.size();
      const std::string_view line(r.notes.data() + pos, eol - pos);
      if (line.find(r.name) != std::string_view::npos) {
        r.sha256 = Find64Hex(line);
        if (!r.sha256.empty()) break;
      }
      pos = eol + 1;
    }
  }
  out = std::move(r);
  return true;
}

// What a channel may offer at all. A pre-release is a nightly ("-nightly.N") or nothing; Stable also refuses a suffixed tag that
// was published without the pre-release mark.
bool Eligible(const Release& r, Channel channel, Version& v) {
  if (r.draft || !ParseVersion(r.tag, v)) return false;
  if (!r.prerelease && !v.pre) return true;
  return channel == Channel::Nightly && v.nightly > 0;
}
}  // namespace

bool ParseRelease(std::string_view json, Release& out, std::string& error, bool installed) {
  Json root;
  if (!Reader(json).Parse(root)) { error = "The answer is not valid JSON."; return false; }
  return FromJson(root, out, error, installed);
}

bool ParseReleaseList(std::string_view json, std::vector<Release>& out, std::string& error, bool installed) {
  out.clear();
  Json root;
  if (!Reader(json).Parse(root) || (root.t != Json::T::Arr && root.t != Json::T::Obj)) { error = "The answer is not valid JSON."; return false; }
  std::string skipped;  // (why one release is left out is not the answer's error)
  Release r;
  if (root.t == Json::T::Obj) {
    if (!FromJson(root, r, error, installed)) return false;
    out.push_back(std::move(r));
    return true;
  }
  for (const Json& one : root.arr)
    if (FromJson(one, r, skipped, installed)) out.push_back(std::move(r));
  return true;
}

bool ChooseOffer(const std::vector<Release>& releases, std::string_view current, Channel channel, std::string_view skippedTag, Offer& out) {
  Version cur, best;
  if (!ParseVersion(current, cur)) return false;
  const Release* pick = nullptr;
  for (const Release& r : releases) {
    Version v;
    if (Eligible(r, channel, v) && (!pick || Compare(v, best) > 0)) pick = &r, best = v;
  }
  if (!pick || (!skippedTag.empty() && skippedTag == pick->tag)) return false;
  const int order = Compare(best, cur);
  const bool back = order < 0 && channel == Channel::Stable && cur.pre;
  if (order <= 0 && !back) return false;
  out = {*pick, back};
  return true;
}

// ---- network ----
bool FetchReleases(Channel channel, std::string& json, std::string& error) {
  json.clear();
  return Get(kLatestHost, channel == Channel::Nightly ? kListPath : kLatestPath, INTERNET_DEFAULT_HTTPS_PORT, L"application/vnd.github+json", false,
             [&](const char* d, std::size_t n, std::uint64_t) {
               if (json.size() + n > (8u << 20)) return false;  // (a release is a few KB, the list 30 of them)
               json.append(d, n);
               return true;
             },
             nullptr, error);
}

bool Download(const std::string& url, const fs::path& dest, const std::function<void(std::uint64_t, std::uint64_t)>& progress,
              const std::atomic<bool>& cancel, std::string& error) {
  const std::wstring w = Widen(url);
  URL_COMPONENTSW uc = {};
  uc.dwStructSize = sizeof uc;
  uc.dwSchemeLength = uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(w.c_str(), static_cast<DWORD>(w.size()), 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) { error = "Only https downloads are accepted."; return false; }
  const std::wstring host(uc.lpszHostName, uc.dwHostNameLength), path = std::wstring(uc.lpszUrlPath, uc.dwUrlPathLength) + std::wstring(uc.lpszExtraInfo, uc.dwExtraInfoLength);
  std::error_code ec;
  fs::create_directories(dest.parent_path(), ec);
  const fs::path part = dest.wstring() + L".part";
  std::ofstream out(part, std::ios::binary | std::ios::trunc);
  if (!out) { error = "The download file could not be created."; return false; }
  std::uint64_t done = 0;
  const bool ok = Get(host, path, uc.nPort, L"application/octet-stream", true,
                      [&](const char* d, std::size_t n, std::uint64_t total) {
                        out.write(d, static_cast<std::streamsize>(n));
                        done += n;
                        if (progress) progress(done, total);
                        return static_cast<bool>(out);
                      },
                      &cancel, error);
  out.close();
  if (!ok) {
    fs::remove(part, ec);  // (our own partial file)
    return false;
  }
  fs::remove(dest, ec);
  fs::rename(part, dest, ec);
  if (ec) { error = "The download could not be finished."; return false; }
  return true;
}

// ---- hashing ----
bool Sha256File(const fs::path& file, std::string& hexLower) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
  bool ok = BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0;
  std::vector<char> buf(1 << 20);
  while (ok && in) {
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const std::streamsize n = in.gcount();
    if (n > 0) ok = BCryptHashData(hash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(n), 0) == 0;
  }
  unsigned char digest[32] = {};
  ok = ok && in.eof() && BCryptFinishHash(hash, digest, sizeof digest, 0) == 0;
  if (hash) BCryptDestroyHash(hash);
  BCryptCloseAlgorithmProvider(alg, 0);
  if (!ok) return false;
  static const char* kHex = "0123456789abcdef";
  hexLower.clear();
  for (unsigned char b : digest) {
    hexLower += kHex[b >> 4];
    hexLower += kHex[b & 15];
  }
  return true;
}

bool VerifySha256(const fs::path& file, std::string_view expectedHex) {
  std::string want(expectedHex);
  std::transform(want.begin(), want.end(), want.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
  if (want.size() != 64 || !std::all_of(want.begin(), want.end(), IsHex)) return false;
  std::string got;
  return Sha256File(file, got) && got == want;
}

}  // namespace update
