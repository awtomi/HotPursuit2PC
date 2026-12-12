#include "upscale_models.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <vector>

#include "esrgan_import.h"
#include "storage.h"

namespace hp2models {
namespace {

std::wstring Wide(const char* s) {
  std::wstring w;
  for (; s && *s; ++s) w += static_cast<wchar_t>(static_cast<unsigned char>(*s));
  return w;
}

bool EqNoCase(const std::wstring& a, const std::wstring& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (std::towlower(a[i]) != std::towlower(b[i])) return false;
  return true;
}

// A regular file called `name` (any case) up to 3 folders deep under `dir`; links are never entered or returned.
fs::path FindFile(const fs::path& dir, const std::wstring& name) {
  std::error_code ec;
  for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    if (it->is_symlink(e2)) {
      if (it->is_directory(e2)) it.disable_recursion_pending();
      continue;
    }
    if (it.depth() > 3) {
      it.disable_recursion_pending();
      continue;
    }
    if (it->is_regular_file(e2) && !e2 && EqNoCase(it->path().filename().wstring(), name)) return it->path();
  }
  return {};
}

Status FromZip(hp2esrgan::Status s) {
  using Z = hp2esrgan::Status;
  switch (s) {
    case Z::Ok: return Status::Ok;
    case Z::Cancelled: return Status::Cancelled;
    case Z::OpenFailed: return Status::OpenFailed;
    case Z::Unsupported: return Status::Unsupported;
    case Z::Unsafe: return Status::Unsafe;
    case Z::TooBig: return Status::TooBig;
    case Z::WriteFailed: return Status::WriteFailed;
    default: return Status::Corrupt;
  }
}

void RemoveInside(const fs::path& root, const fs::path& p) {  // our own staging / .part files only
  std::error_code ec;
  if (hp2storage::IsInsideRoot(root, p)) fs::remove_all(p, ec);
}

bool IsZip(const fs::path& p) {
  std::wstring e = p.extension().wstring();
  std::transform(e.begin(), e.end(), e.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return e == L".zip";
}

}  // namespace

bool IsInstalled(const fs::path& dataRoot, const Known& k, std::span<const KnownPth> allowPth) {
  std::error_code ec;
  for (const FileSpec* f : {&k.param, &k.bin}) {
    const fs::path p = ModelsDir(dataRoot) / Wide(f->name);
    if (!fs::is_regular_file(p, ec) || fs::is_symlink(p, ec)) return false;
    const std::uintmax_t sz = fs::file_size(p, ec);
    if (ec || sz == 0) return false;
    if (f->size && sz != f->size && !IsConvertedLocally(ModelsDir(dataRoot), k.id, allowPth)) return false;
  }
  return true;
}

fs::path FindUpscaleModel(const fs::path& dataRoot, std::string_view id, std::span<const Known> allow) {
  for (const Known& k : allow)
    if (id == k.id && IsInstalled(dataRoot, k)) return ModelsDir(dataRoot) / Wide(k.param.name);
  return {};
}

Result InstallModel(const Options& o) {
  Result r;
  const auto fail = [&](Status s, std::wstring d = {}) {
    r.status = s;
    r.detail = std::move(d);
    return r;
  };
  const auto cancelled = [&] { return o.cancel && o.cancel->load(); };
  const auto report = [&](double f, const std::wstring& w) {
    if (o.progress) o.progress(f, w);
  };
  std::error_code ec;
  if (o.dataRoot.empty() || !fs::is_directory(o.dataRoot, ec)) return fail(Status::WriteFailed, L"data folder");

  // 1. The folder to look in: the source itself, or a staging folder with the zip extracted.
  fs::path staging, searchDir = o.source;
  struct Cleanup {
    const fs::path& root;
    fs::path& dir;
    ~Cleanup() {
      if (!dir.empty()) RemoveInside(root, dir);
    }
  } cleanup{o.dataRoot, staging};
  if (fs::is_directory(o.source, ec)) {
    if (fs::is_symlink(o.source, ec)) return fail(Status::Unsafe, o.source.filename().wstring());
  } else if (fs::is_regular_file(o.source, ec) && IsZip(o.source)) {
    staging = o.dataRoot / (L".upscale-model-import-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    hp2esrgan::Limits lim;
    lim.maxTotal = 768ull << 20;
    lim.maxEntries = 200;
    std::wstring d;
    report(0.0, L"Reading");
    const hp2esrgan::Status zs = hp2esrgan::ExtractZip(o.source, staging, o.dataRoot, lim, o.cancel, [&](double f, const std::wstring& w) { report(f * 0.6, w); }, nullptr, &d);
    if (zs != hp2esrgan::Status::Ok) {
      staging.clear();  // (ExtractZip removed its own staging folder)
      return fail(FromZip(zs), d);
    }
    searchDir = staging;
  } else {
    return fail(Status::OpenFailed);
  }
  if (cancelled()) return fail(Status::Cancelled);

  // 2. Which allowlisted pair is in there.
  const Known* found = nullptr;
  fs::path srcParam, srcBin;
  std::wstring partial;
  for (const Known& k : o.allow) {
    const fs::path pa = FindFile(searchDir, Wide(k.param.name)), bi = FindFile(searchDir, Wide(k.bin.name));
    if (!pa.empty() && !bi.empty()) {
      found = &k;
      srcParam = pa;
      srcBin = bi;
      break;
    }
    if (partial.empty() && (!pa.empty() || !bi.empty())) partial = Wide(pa.empty() ? k.param.name : k.bin.name);  // the missing half
  }
  if (!found) return fail(Status::Unknown, partial);  // no refusal detail beyond the missing half: unknown models are never named
  if (!IsPinned(*found)) return fail(Status::NotPinned, Wide(found->display));

  // 3. Size check on the source (cheap), copy to .part files, hash the COPIES (what will be installed), then rename.
  struct Item {
    const FileSpec* spec;
    fs::path src, part, dst;
  } items[2] = {{&found->bin, srcBin, {}, {}}, {&found->param, srcParam, {}, {}}};  // bin first: the .param (checked by IsInstalled) lands last
  const fs::path dir = ModelsDir(o.dataRoot);
  fs::create_directories(dir, ec);
  if (ec) return fail(Status::WriteFailed, dir.wstring());
  for (Item& it : items) {
    const std::uintmax_t sz = fs::file_size(it.src, ec);
    if (ec || sz != it.spec->size) return fail(Status::Mismatch, Wide(it.spec->name));
    it.dst = dir / Wide(it.spec->name);
    it.part = dir / (Wide(it.spec->name) + L".part");
  }
  const auto dropParts = [&] {
    for (Item& it : items) RemoveInside(o.dataRoot, it.part);
  };
  double step = 0.6;
  for (Item& it : items) {
    if (cancelled()) {
      dropParts();
      return fail(Status::Cancelled);
    }
    report(step, Wide(it.spec->name));
    fs::copy_file(it.src, it.part, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      dropParts();
      return fail(Status::WriteFailed, Wide(it.spec->name));
    }
    step += 0.15;
    std::string hex;
    if (!hp2esrgan::Sha256Hex(it.part, hex) || hex != it.spec->sha256 || fs::file_size(it.part, ec) != it.spec->size) {
      dropParts();
      return fail(Status::Mismatch, Wide(it.spec->name));
    }
    step += 0.05;
  }
  if (cancelled()) {
    dropParts();
    return fail(Status::Cancelled);
  }
  report(0.95, L"Installing");
  for (Item& it : items) {
    fs::rename(it.part, it.dst, ec);  // atomic replace on the same volume
    if (ec) {
      dropParts();
      return fail(Status::WriteFailed, Wide(it.spec->name));
    }
  }
  report(1.0, L"Done");
  r.status = Status::Ok;
  r.id = found->id;
  return r;
}

// ---- direct .pth import ----

const KnownPth* MatchPth(std::string_view sha256, std::uint64_t size, std::span<const KnownPth> allow) {
  for (const KnownPth& k : allow) {
    const std::string_view want = k.sha256;
    if (want.size() != sha256.size() || k.size != size) continue;
    bool same = true;
    for (std::size_t i = 0; i < want.size() && same; ++i)
      same = std::tolower(static_cast<unsigned char>(sha256[i])) == std::tolower(static_cast<unsigned char>(want[i]));
    if (same) return &k;
  }
  return nullptr;
}

bool PlausiblePair(const fs::path& param, const fs::path& bin) {
  std::error_code ec;
  if (!fs::is_regular_file(param, ec) || !fs::is_regular_file(bin, ec)) return false;
  const std::uintmax_t bs = fs::file_size(bin, ec);
  if (ec || bs <= (1u << 20)) return false;
  std::ifstream f(param, std::ios::binary);
  char magic[7] = {};
  f.read(magic, 7);
  return f.gcount() == 7 && std::string_view(magic, 7) == "7767517";
}

namespace {
fs::path NotePath(const fs::path& modelsDir, std::string_view id) { return modelsDir / (Wide(std::string(id).c_str()) + L".converted.ini"); }
}  // namespace

bool IsConvertedLocally(const fs::path& modelsDir, std::string_view id, std::span<const KnownPth> allow) {
  std::ifstream f(NotePath(modelsDir, id), std::ios::binary);
  if (!f) return false;
  std::string line, sha;
  bool converted = false;
  while (std::getline(f, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (line == "converted=1") converted = true;
    else if (line.rfind("source_pth_sha256=", 0) == 0) sha = line.substr(18);
  }
  if (!converted) return false;
  for (const KnownPth& k : allow)
    if (id == k.id && sha == k.sha256) return true;
  return false;
}

std::wstring QuoteArg(const std::wstring& a) {
  if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
  std::wstring out = L"\"";
  std::size_t backslashes = 0;
  for (const wchar_t c : a) {
    if (c == L'\\') {
      ++backslashes;
      continue;
    }
    if (c == L'"') out.append(backslashes * 2 + 1, L'\\');
    else out.append(backslashes, L'\\');
    backslashes = 0;
    out += c;
  }
  out.append(backslashes * 2, L'\\');
  out += L'"';
  return out;
}

std::wstring BuildConvertCommand(const fs::path& host, const fs::path& script, const fs::path& pth, const fs::path& outDir, const fs::path& python,
                                 const fs::path& pnnx) {
  std::wstring c = QuoteArg(host.wstring()) + L" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File " + QuoteArg(script.wstring());
  c += L" -Pth " + QuoteArg(pth.wstring()) + L" -OutDir " + QuoteArg(outDir.wstring());
  if (!python.empty()) c += L" -Python " + QuoteArg(python.wstring());
  if (!pnnx.empty()) c += L" -Pnnx " + QuoteArg(pnnx.wstring());
  return c;
}

ConvertExit MapConvertExit(int code) {
  switch (code) {
    case 0: return ConvertExit::Ok;
    case 10: return ConvertExit::OkDiffers;
    case 11: return ConvertExit::WrongPth;
    case 1: return ConvertExit::BadArgs;
    case 2: return ConvertExit::PthUnreadable;
    case 3: return ConvertExit::NoPython;
    case 4: return ConvertExit::NoTorch;
    case 5: return ConvertExit::NoPnnx;
    case 6: return ConvertExit::TraceFailed;
    case 7: return ConvertExit::PnnxFailed;
    default: return ConvertExit::Unknown;
  }
}

fs::path FindOnPath(const std::wstring& exeName) {
  const DWORD n = GetEnvironmentVariableW(L"PATH", nullptr, 0);
  if (n == 0) return {};
  std::wstring path(n, L'\0');
  path.resize(GetEnvironmentVariableW(L"PATH", path.data(), n));
  std::error_code ec;
  std::size_t pos = 0;
  while (pos <= path.size()) {
    std::size_t e = path.find(L';', pos);
    if (e == std::wstring::npos) e = path.size();
    std::wstring dir = path.substr(pos, e - pos);
    pos = e + 1;
    if (dir.size() >= 2 && dir.front() == L'"' && dir.back() == L'"') dir = dir.substr(1, dir.size() - 2);
    if (dir.empty() || !fs::path(dir).is_absolute()) continue;
    const fs::path cand = fs::path(dir) / (exeName + L".exe");
    if (fs::is_regular_file(cand, ec)) return cand;
  }
  return {};
}

RunResult RunHidden(const std::wstring& commandLine, const fs::path& logFile, unsigned timeoutMs, std::atomic<bool>* cancel) {
  RunResult rr;
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  HANDLE out = CreateFileW(logFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  HANDLE job = CreateJobObjectW(nullptr, nullptr);
  const auto closeAll = [&](HANDLE proc, HANDLE thr) {
    if (thr) CloseHandle(thr);
    if (proc) CloseHandle(proc);
    if (job) CloseHandle(job);  // KILL_ON_JOB_CLOSE: nothing outlives this call
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
  };
  if (out == INVALID_HANDLE_VALUE || in == INVALID_HANDLE_VALUE || !job) {
    closeAll(nullptr, nullptr);
    return rr;
  }
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
  li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof(li));
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
  si.wShowWindow = SW_HIDE;
  si.hStdInput = in;
  si.hStdOutput = out;
  si.hStdError = out;
  PROCESS_INFORMATION pi{};
  std::wstring cl = commandLine;  // CreateProcessW may modify the buffer
  if (!CreateProcessW(nullptr, cl.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
    closeAll(nullptr, nullptr);
    return rr;
  }
  rr.started = true;
  AssignProcessToJobObject(job, pi.hProcess);
  ResumeThread(pi.hThread);
  const ULONGLONG t0 = GetTickCount64();
  for (;;) {
    if (WaitForSingleObject(pi.hProcess, 200) == WAIT_OBJECT_0) break;
    if (cancel && cancel->load()) {
      rr.cancelled = true;
      break;
    }
    if (GetTickCount64() - t0 > timeoutMs) {
      rr.timedOut = true;
      break;
    }
  }
  if (rr.cancelled || rr.timedOut) {
    TerminateJobObject(job, 1);
    WaitForSingleObject(pi.hProcess, 5000);
  }
  DWORD code = 0;
  GetExitCodeProcess(pi.hProcess, &code);
  rr.exitCode = code;
  closeAll(pi.hProcess, pi.hThread);
  // The tail of the output (what the script printed last), for the message.
  std::ifstream f(logFile, std::ios::binary | std::ios::ate);
  if (f) {
    const std::streamoff sz = f.tellg();
    const std::streamoff take = std::min<std::streamoff>(sz, 300);
    std::string buf(static_cast<std::size_t>(take), '\0');
    f.seekg(sz - take);
    f.read(buf.data(), take);
    for (char& c : buf)
      if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    while (!buf.empty() && buf.back() == ' ') buf.pop_back();
    for (const char c : buf) rr.tail += static_cast<wchar_t>(static_cast<unsigned char>(c));
  }
  return rr;
}

PthResult InstallConverted(const fs::path& staging, const fs::path& dataRoot, const KnownPth& src, std::span<const Known> allow) {
  PthResult r;
  const auto fail = [&](PthStatus s, std::wstring d = {}) {
    r.status = s;
    r.detail = std::move(d);
    return r;
  };
  const Known* k = nullptr;
  for (const Known& c : allow)
    if (std::string_view(c.id) == src.id) k = &c;
  if (!k || !IsPinned(*k)) return fail(PthStatus::UnknownPth);
  const fs::path sp = staging / Wide(k->param.name), sb = staging / Wide(k->bin.name);
  if (!PlausiblePair(sp, sb)) return fail(PthStatus::BadOutput, Wide(k->bin.name));
  std::error_code ec;
  const fs::path dir = ModelsDir(dataRoot);
  fs::create_directories(dir, ec);
  if (ec) return fail(PthStatus::WriteFailed, dir.wstring());
  bool identical = true;
  struct Item {
    const FileSpec* spec;
    fs::path src, part, dst;
  } items[2] = {{&k->bin, sb, {}, {}}, {&k->param, sp, {}, {}}};  // bin first: the .param lands last
  for (Item& it : items) {
    it.dst = dir / Wide(it.spec->name);
    it.part = dir / (Wide(it.spec->name) + L".part");
    std::string hex;
    if (!hp2esrgan::Sha256Hex(it.src, hex)) return fail(PthStatus::BadOutput, Wide(it.spec->name));
    if (hex != it.spec->sha256 || fs::file_size(it.src, ec) != it.spec->size) identical = false;
  }
  const auto dropParts = [&] {
    for (Item& it : items) RemoveInside(dataRoot, it.part);
  };
  for (Item& it : items) {
    fs::copy_file(it.src, it.part, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      dropParts();
      return fail(PthStatus::WriteFailed, Wide(it.spec->name));
    }
  }
  const fs::path note = NotePath(dir, k->id);
  if (!identical) {  // provenance first: a half install is then still explained, and IsInstalled accepts the converted sizes
    std::ofstream n(note, std::ios::binary | std::ios::trunc);
    n << "[converted]\r\nsource_pth_sha256=" << src.sha256 << "\r\nconverted=1\r\n";
    n.close();
    if (!n) {
      dropParts();
      return fail(PthStatus::WriteFailed, note.filename().wstring());
    }
  } else {
    RemoveInside(dataRoot, note);  // our own stale note of an earlier local conversion
  }
  for (Item& it : items) {
    fs::rename(it.part, it.dst, ec);
    if (ec) {
      dropParts();
      return fail(PthStatus::WriteFailed, Wide(it.spec->name));
    }
  }
  r.status = identical ? PthStatus::OkPinned : PthStatus::Ok;
  r.id = k->id;
  return r;
}

PthResult ConvertPth(const PthOptions& o) {
  PthResult r;
  const auto fail = [&](PthStatus s, std::wstring d = {}) {
    r.status = s;
    r.detail = std::move(d);
    return r;
  };
  const auto report = [&](double f, const std::wstring& w) {
    if (o.progress) o.progress(f, w);
  };
  const auto cancelled = [&] { return o.cancel && o.cancel->load(); };
  std::error_code ec;
  if (o.dataRoot.empty() || !fs::is_directory(o.dataRoot, ec)) return fail(PthStatus::WriteFailed, L"data folder");

  // 1. The source must be an allowlisted .pth (hash + size), checked before anything else runs.
  report(0.02, L"Checking the .pth");
  std::string hex;
  const std::uintmax_t sz = fs::is_regular_file(o.pth, ec) ? fs::file_size(o.pth, ec) : 0;
  if (ec || sz == 0 || !hp2esrgan::Sha256Hex(o.pth, hex)) return fail(PthStatus::ReadFailed);
  const KnownPth* kp = MatchPth(hex, sz, o.allowPth);
  if (!kp) return fail(PthStatus::UnknownPth);
  if (cancelled()) return fail(PthStatus::Cancelled);

  // 2. The tools, looked up now (settings, then PATH only).
  if (!fs::is_regular_file(o.script, ec)) return fail(PthStatus::NoScript, o.script.wstring());
  fs::path host = o.host;
  if (host.empty()) {
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    host = fs::path(sys) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
  }
  fs::path python = o.python, pnnx = o.pnnx;
  if (python.empty() || !fs::is_regular_file(python, ec)) python = FindOnPath(L"python");
  if (python.empty()) return fail(PthStatus::NoPython);
  if (pnnx.empty() || !fs::is_regular_file(pnnx, ec)) pnnx = FindOnPath(L"pnnx");
  if (pnnx.empty()) return fail(PthStatus::NoPnnx);

  // 3. Run the script into a staging folder under <data>\tmp.
  fs::path staging = o.dataRoot / L"tmp" / (L"pth-convert-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  const fs::path outDir = staging / L"out";
  struct Cleanup {
    const fs::path& root;
    fs::path& dir;
    ~Cleanup() {
      if (!dir.empty()) RemoveInside(root, dir);
    }
  } cleanup{o.dataRoot, staging};
  fs::create_directories(outDir, ec);
  if (ec) return fail(PthStatus::WriteFailed, staging.wstring());
  report(0.05, L"Converting");
  const RunResult rr = RunHidden(BuildConvertCommand(host, o.script, o.pth, outDir, python, pnnx), staging / L"convert.log", o.timeoutMs, o.cancel);
  if (!rr.started) return fail(PthStatus::LaunchFailed, host.wstring());
  if (rr.cancelled) return fail(PthStatus::Cancelled);
  if (rr.timedOut) return fail(PthStatus::TimedOut);
  r.exit = MapConvertExit(static_cast<int>(rr.exitCode));
  if (!ConvertProduced(r.exit)) return fail(PthStatus::ConvertFailed, std::to_wstring(rr.exitCode) + L": " + rr.tail);

  // 4. Install (the source .pth matched the allowlist; the outputs only have to be plausible).
  report(0.9, L"Installing");
  PthResult ir = InstallConverted(outDir, o.dataRoot, *kp, o.allow);
  ir.exit = r.exit;
  return ir;
}

}  // namespace hp2models
