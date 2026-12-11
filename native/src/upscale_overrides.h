// User override table <data root>\hp2-upscale-classes.txt (header only, pure; the text is never trusted beyond the line).
//   # hp2-upscale-classes v1
//   <HASH16>           <model>   exact texture (16 hex digits, any case)
//   <HASH16>-<W>x<H>   <model>   exact size variant
//   *-<W>x<H>          <model>   every texture of that size
// <model>: std | nomos | lanczos (aliases x4plus, nomos8ksc) | auto (no override; wins over less specific rules).
// Anything after '#' is a comment. Unknown lines are ignored and reported in `log`.
// Precedence: exact size variant > hash > size wildcard; none = no override (the classifier decides).
#pragma once
#include "upscale_class.h"

#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace texup {

class Overrides {
 public:
  // Parse `text`; skipped lines are described in `log` (optional).
  static Overrides Parse(const std::string& text, std::vector<std::string>* log = nullptr) {
    Overrides o;
    std::size_t at = 0;
    int lineNo = 0;
    while (at < text.size()) {
      std::size_t end = text.find('\n', at);
      if (end == std::string::npos) end = text.size();
      std::string line = text.substr(at, end - at);
      at = end + 1;
      ++lineNo;
      const std::size_t hash = line.find('#');
      if (hash != std::string::npos) line.resize(hash);
      std::vector<std::string> tok;
      std::string cur;
      for (const char c : line) {
        if (c == ' ' || c == '\t' || c == '\r') {
          if (!cur.empty()) tok.push_back(std::move(cur)), cur.clear();
        } else {
          cur += c;
        }
      }
      if (!cur.empty()) tok.push_back(std::move(cur));
      if (tok.empty()) continue;
      const auto skip = [&](const char* why) {
        if (log) log->push_back("line " + std::to_string(lineNo) + ": " + why);
      };
      if (tok.size() != 2) {
        skip("expected '<key> <model>'");
        continue;
      }
      int model = 0;
      if (!ParseModel(tok[1], model)) {
        skip("unknown model");
        continue;
      }
      std::string key;
      if (!NormaliseKey(tok[0], key)) {
        skip("bad key");
        continue;
      }
      o.rules_[key] = model;
    }
    return o;
  }

  // `key` = "<HASH>-<W>x<H>" (the texture's file name without .png).
  std::optional<Model> Lookup(const std::string& key) const {
    std::string k;
    if (!NormaliseKey(key, k) || k.size() < 17 || k[16] != '-') return std::nullopt;
    const std::string size = k.substr(16);  // "-WxH"
    for (const std::string& cand : {k, k.substr(0, 16), "*" + size}) {
      const auto it = rules_.find(cand);
      if (it == rules_.end()) continue;
      if (it->second < 0) return std::nullopt;  // auto
      return static_cast<Model>(it->second);
    }
    return std::nullopt;
  }

  std::size_t Count() const { return rules_.size(); }

 private:
  static bool ParseModel(const std::string& w, int& out) {
    std::string s;
    for (const char c : w) s += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    if (s == "std" || s == "x4plus") out = static_cast<int>(Model::Std);
    else if (s == "nomos" || s == "nomos8ksc") out = static_cast<int>(Model::Nomos);
    else if (s == "lanczos") out = static_cast<int>(Model::Lanczos);
    else if (s == "auto") out = -1;
    else return false;
    return true;
  }
  static bool IsHex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
  static bool ParseSize(const std::string& s, std::size_t from) {  // "WxH", 1..5 digits each
    const std::size_t x = s.find('x', from);
    if (x == std::string::npos || x == from || x - from > 5 || s.size() - x - 1 == 0 || s.size() - x - 1 > 5) return false;
    for (std::size_t i = from; i < s.size(); ++i)
      if (i != x && (s[i] < '0' || s[i] > '9')) return false;
    return true;
  }
  // "<16 hex>", "<16 hex>-WxH" or "*-WxH" -> upper-case canonical form ("*" kept); false = malformed.
  static bool NormaliseKey(const std::string& in, std::string& out) {
    out.clear();
    if (in.size() >= 3 && in[0] == '*' && in[1] == '-') {
      if (!ParseSize(in, 2)) return false;
      out = "*" + in.substr(1);
      return true;
    }
    if (in.size() < 16) return false;
    for (std::size_t i = 0; i < 16; ++i) {
      if (!IsHex(in[i])) return false;
      out += static_cast<char>(in[i] >= 'a' && in[i] <= 'f' ? in[i] - 'a' + 'A' : in[i]);
    }
    if (in.size() == 16) return true;
    if (in[16] != '-' || !ParseSize(in, 17)) return false;
    out += in.substr(16);
    return true;
  }

  std::map<std::string, int> rules_;
};

}  // namespace texup
