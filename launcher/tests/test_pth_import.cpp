// Direct .pth import (upscale_models.h, section "direct .pth import"): the known-.pth allowlist, pair plausibility, command-line quoting,
// exit-code mapping through a FAKE converter (a .cmd our own test writes into scratch: no python, no pnnx, no real conversion),
// staging -> install with the provenance note, and the refusal of unknown .pth files.
#include <windows.h>
#include <process.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "esrgan_import.h"
#include "minitest.h"
#include "upscale_models.h"

using namespace hp2models;

namespace {

fs::path Scratch(const char* tag) {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / (std::string("test-pth-") + tag + "-" + std::to_string(_getpid())) / "with space";
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p);
  return p;
}
void Drop(const fs::path& p) {
  std::error_code ec;
  fs::remove_all(p.parent_path(), ec);
}
void Put(const fs::path& f, const std::string& content) {
  fs::create_directories(f.parent_path());
  std::ofstream o(f, std::ios::binary | std::ios::trunc);
  o.write(content.data(), static_cast<std::streamsize>(content.size()));
}
bool Exists(const fs::path& f) {
  std::error_code ec;
  return fs::exists(f, ec);
}
std::string Hash(const fs::path& f) {
  std::string h;
  hp2esrgan::Sha256Hex(f, h);
  return h;
}
bool NothingLeftIn(const fs::path& dir) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return true;
  return fs::directory_iterator(dir, ec) == fs::directory_iterator();
}

const std::string kBin(1300000, 'W');  // > 1 MB: plausible weights
const std::string kParamFake = "7767517\r\n";  // what the fake converter's "echo" writes

// The fake converter: parses -OutDir like the real script's host line, writes a pair, exits with `code`.
fs::path WriteFake(const fs::path& dir, int code, bool spin = false) {
  Put(dir / "big.bin", kBin);
  std::string s = "@echo off\r\nset \"OUT=\"\r\n:loop\r\nif \"%~1\"==\"\" goto done\r\nif /i \"%~1\"==\"-OutDir\" set \"OUT=%~2\"\r\nshift\r\ngoto loop\r\n:done\r\n";
  s += "if \"%OUT%\"==\"\" exit /b 1\r\n";
  if (spin) s += "for /l %%i in (1,1,2000000000) do rem\r\n";
  s += "echo fake converter output line\r\n";
  s += ">\"%OUT%\\TestModel-x4.param\" echo 7767517\r\n";
  s += "copy /y \"%~dp0big.bin\" \"%OUT%\\TestModel-x4.bin\" >nul\r\n";
  s += "exit /b " + std::to_string(code) + "\r\n";
  const fs::path f = dir / "fake host.cmd";
  Put(f, s);
  return f;
}

// An injectable table: pinned values that DIFFER from what the fake produces (a converted pair), or EQUAL to it (pinned install).
struct Tables {
  std::string pthSha, binSha, paramSha;
  std::string wrongSha = std::string(64, 'a');
  Known differs[1], same[1];
  KnownPth pth[1];
  Tables(const fs::path& dir) {
    Put(dir / "model.pth", "pretend pytorch weights");
    pthSha = Hash(dir / "model.pth");
    Put(dir / "ref.param", kParamFake);
    Put(dir / "ref.bin", kBin);
    paramSha = Hash(dir / "ref.param");
    binSha = Hash(dir / "ref.bin");
    pth[0] = {"TestModel-x4", pthSha.c_str(), 23};
    same[0] = {"TestModel-x4", "Test", "CC BY 4.0", {"TestModel-x4.param", kParamFake.size(), paramSha.c_str()}, {"TestModel-x4.bin", kBin.size(), binSha.c_str()}};
    differs[0] = {"TestModel-x4", "Test", "CC BY 4.0", {"TestModel-x4.param", 1234, wrongSha.c_str()}, {"TestModel-x4.bin", 33424520, wrongSha.c_str()}};
  }
};

PthOptions Opts(const fs::path& dir, const Tables& t, const fs::path& host) {
  PthOptions o;
  o.pth = dir / "model.pth";
  o.dataRoot = dir / "data";
  fs::create_directories(o.dataRoot);
  Put(dir / "script.ps1", "# stands in for tools/convert-pth-to-ncnn.ps1");
  Put(dir / "python.exe", "x");
  Put(dir / "pnnx.exe", "x");
  o.script = dir / "script.ps1";
  o.host = host;
  o.python = dir / "python.exe";
  o.pnnx = dir / "pnnx.exe";
  o.allowPth = t.pth;
  o.allow = t.differs;
  o.timeoutMs = 60000;
  return o;
}

}  // namespace

TEST(known_pth_allowlist_matching) {
  int seen = 0;
  for (const KnownPth& k : kKnownPth) {
    ++seen;
    const std::string s = k.sha256;
    CHECK(s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos);
    CHECK(k.size > 0);
    bool hasModel = false;  // every convertible .pth names a Known model of the closed table
    for (const Known& m : kKnownModels) hasModel = hasModel || std::string(m.id) == k.id;
    CHECK(hasModel);
  }
  CHECK(seen >= 1);
  const KnownPth& n = kKnownPth[0];
  CHECK(MatchPth(n.sha256, n.size) == &n);
  std::string upper = n.sha256;
  std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  CHECK(MatchPth(upper, n.size) == &n);                        // case-insensitive hash
  CHECK(MatchPth(n.sha256, n.size + 1) == nullptr);            // right hash, wrong size
  CHECK(MatchPth(std::string(64, '0'), n.size) == nullptr);    // unknown hash
  CHECK(MatchPth("", n.size) == nullptr);
  CHECK(MatchPth(std::string(n.sha256).substr(0, 63), n.size) == nullptr);
}

TEST(pair_plausibility) {
  const fs::path r = Scratch("plaus");
  Put(r / "a.param", "7767517\n1 1\n");
  Put(r / "a.bin", kBin);
  CHECK(PlausiblePair(r / "a.param", r / "a.bin"));
  Put(r / "b.param", "7767518\n");
  CHECK(!PlausiblePair(r / "b.param", r / "a.bin"));          // wrong magic
  Put(r / "small.bin", std::string(1000, 'x'));
  CHECK(!PlausiblePair(r / "a.param", r / "small.bin"));      // .bin too small
  Put(r / "short.param", "776");
  CHECK(!PlausiblePair(r / "short.param", r / "a.bin"));      // shorter than the magic
  CHECK(!PlausiblePair(r / "missing.param", r / "a.bin"));
  CHECK(!PlausiblePair(r / "a.param", r / "missing.bin"));
  Drop(r);
}

TEST(command_line_quoting_roundtrips_through_the_windows_parser) {
  CHECK(QuoteArg(L"plain") == L"plain");
  CHECK(QuoteArg(L"") == L"\"\"");
  const std::vector<std::wstring> nasty = {L"C:\\Program Files\\Py thon\\python.exe", L"D:\\a b\\dir with space\\", L"say \"hi\"", L"x\\\"y", L"tab\there", L"C:\\no\\space\\f.pth"};
  for (const std::wstring& a : nasty) {
    const std::wstring cl = L"prog.exe " + QuoteArg(a) + L" last";
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(cl.c_str(), &argc);
    CHECK(argv != nullptr && argc == 3);
    if (argv && argc == 3) CHECK(std::wstring(argv[1]) == a);
    if (argv) LocalFree(argv);
  }
  const fs::path host = L"C:\\Win dows\\powershell.exe", script = L"D:\\Claude Files\\tools\\convert-pth-to-ncnn.ps1", pth = L"E:\\my models\\a b.pth", out = L"D:\\data dir\\tmp\\out";
  const std::wstring cl = BuildConvertCommand(host, script, pth, out, L"C:\\Py 3\\python.exe", L"");
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(cl.c_str(), &argc);
  CHECK(argv != nullptr);
  if (argv) {
    std::vector<std::wstring> v(argv, argv + argc);
    LocalFree(argv);
    CHECK(v.front() == host.wstring());
    const auto after = [&](const wchar_t* flag) {
      const auto it = std::find(v.begin(), v.end(), flag);
      return it != v.end() && it + 1 != v.end() ? *(it + 1) : std::wstring();
    };
    CHECK(after(L"-File") == script.wstring());
    CHECK(after(L"-Pth") == pth.wstring());
    CHECK(after(L"-OutDir") == out.wstring());
    CHECK(after(L"-Python") == L"C:\\Py 3\\python.exe");
    CHECK(std::find(v.begin(), v.end(), L"-Pnnx") == v.end());  // empty -> omitted: the script falls back to PATH
  }
}

TEST(exit_code_mapping_table) {
  CHECK(MapConvertExit(0) == ConvertExit::Ok);
  CHECK(MapConvertExit(10) == ConvertExit::OkDiffers);
  CHECK(MapConvertExit(11) == ConvertExit::WrongPth);
  CHECK(MapConvertExit(1) == ConvertExit::BadArgs);
  CHECK(MapConvertExit(2) == ConvertExit::PthUnreadable);
  CHECK(MapConvertExit(3) == ConvertExit::NoPython);
  CHECK(MapConvertExit(4) == ConvertExit::NoTorch);
  CHECK(MapConvertExit(5) == ConvertExit::NoPnnx);
  CHECK(MapConvertExit(6) == ConvertExit::TraceFailed);
  CHECK(MapConvertExit(7) == ConvertExit::PnnxFailed);
  CHECK(MapConvertExit(99) == ConvertExit::Unknown);
  CHECK(ConvertProduced(ConvertExit::Ok) && ConvertProduced(ConvertExit::OkDiffers));
  CHECK(!ConvertProduced(ConvertExit::WrongPth) && !ConvertProduced(ConvertExit::PnnxFailed) && !ConvertProduced(ConvertExit::Unknown));
}

TEST(fake_converter_exit_codes_and_install_with_provenance) {
  const fs::path r = Scratch("fake");
  const Tables t(r);
  const fs::path pthBefore = r / "model.pth";
  const std::string pthHash = Hash(pthBefore);

  // exit 10: produced pair differs from the pinned one -> installed with a note, marked converted locally
  PthOptions o = Opts(r, t, WriteFake(r, 10));
  PthResult res = ConvertPth(o);
  CHECK(res.status == PthStatus::Ok);
  CHECK(res.exit == ConvertExit::OkDiffers);
  const fs::path models = ModelsDir(o.dataRoot);
  CHECK(Exists(models / "TestModel-x4.param") && Exists(models / "TestModel-x4.bin"));
  CHECK(Exists(models / "TestModel-x4.converted.ini"));
  CHECK(IsConvertedLocally(models, "TestModel-x4", t.pth));
  CHECK(IsInstalled(o.dataRoot, t.differs[0], t.pth));  // sizes differ from the pinned ones, accepted through the note
  {
    std::ifstream n(models / "TestModel-x4.converted.ini");
    const std::string txt((std::istreambuf_iterator<char>(n)), std::istreambuf_iterator<char>());
    CHECK(txt.find("source_pth_sha256=" + t.pthSha) != std::string::npos);
    CHECK(txt.find("converted=1") != std::string::npos);
  }
  CHECK(NothingLeftIn(o.dataRoot / "tmp"));  // staging removed
  CHECK(Exists(models / "TestModel-x4.bin") && !Exists(models / "TestModel-x4.bin.part"));
  CHECK(Hash(pthBefore) == pthHash && Exists(pthBefore));  // the .pth is never touched
  // without the note the differing sizes are not accepted
  fs::remove(models / "TestModel-x4.converted.ini");
  CHECK(!IsInstalled(o.dataRoot, t.differs[0], t.pth));

  // exit 0 and a pair equal to the pinned one -> the normal pinned install: no note
  o = Opts(r, t, WriteFake(r, 0));
  o.allow = t.same;
  res = ConvertPth(o);
  CHECK(res.status == PthStatus::OkPinned && res.exit == ConvertExit::Ok);
  CHECK(!Exists(models / "TestModel-x4.converted.ini"));
  CHECK(IsInstalled(o.dataRoot, t.same[0]));
  Drop(r);
}

TEST(fake_converter_failures_install_nothing) {
  const fs::path r = Scratch("fail");
  const Tables t(r);
  struct Row {
    int code;
    PthStatus status;
    ConvertExit exit;
  };
  const Row rows[] = {{3, PthStatus::ConvertFailed, ConvertExit::NoPython}, {4, PthStatus::ConvertFailed, ConvertExit::NoTorch},
                      {5, PthStatus::ConvertFailed, ConvertExit::NoPnnx},   {6, PthStatus::ConvertFailed, ConvertExit::TraceFailed},
                      {7, PthStatus::ConvertFailed, ConvertExit::PnnxFailed}, {11, PthStatus::ConvertFailed, ConvertExit::WrongPth},
                      {42, PthStatus::ConvertFailed, ConvertExit::Unknown}};
  for (const Row& row : rows) {
    PthOptions o = Opts(r, t, WriteFake(r, row.code));
    const PthResult res = ConvertPth(o);
    CHECK(res.status == row.status);
    CHECK(res.exit == row.exit);
    CHECK(res.detail.find(std::to_wstring(row.code)) == 0);                       // "<code>: <tail of the output>"
    CHECK(res.detail.find(L"fake converter output line") != std::wstring::npos);  // the captured output
    CHECK(!Exists(ModelsDir(o.dataRoot)) || NothingLeftIn(ModelsDir(o.dataRoot)));
    CHECK(NothingLeftIn(o.dataRoot / "tmp"));
  }
  // a host that does not exist
  PthOptions o = Opts(r, t, r / "no such host.cmd");
  CHECK(ConvertPth(o).status == PthStatus::LaunchFailed);
  // implausible output: the fake writes a small .bin
  o = Opts(r, t, WriteFake(r, 10));
  Put(r / "big.bin", "tiny");  // (WriteFake wrote the big one; the fake copies whatever is there)
  CHECK(ConvertPth(o).status == PthStatus::BadOutput);
  CHECK(!Exists(ModelsDir(o.dataRoot) / "TestModel-x4.bin"));
  Drop(r);
}

TEST(timeout_and_cancel_stop_the_converter) {
  const fs::path r = Scratch("time");
  const Tables t(r);
  PthOptions o = Opts(r, t, WriteFake(r, 0, true));
  o.timeoutMs = 1500;
  const ULONGLONG t0 = GetTickCount64();
  CHECK(ConvertPth(o).status == PthStatus::TimedOut);
  CHECK(GetTickCount64() - t0 < 30000);
  CHECK(NothingLeftIn(o.dataRoot / "tmp"));
  std::atomic<bool> cancel{true};
  o.cancel = &cancel;
  o.timeoutMs = 60000;
  CHECK(ConvertPth(o).status == PthStatus::Cancelled);
  Drop(r);
}

TEST(unknown_pth_is_refused_before_anything_runs) {
  const fs::path r = Scratch("unknown");
  const Tables t(r);
  PthOptions o = Opts(r, t, WriteFake(r, 0));
  Put(o.pth, "some other weights, e.g. a non-commercial model");
  const PthResult res = ConvertPth(o);
  CHECK(res.status == PthStatus::UnknownPth);
  CHECK(!Exists(o.dataRoot / "tmp") || NothingLeftIn(o.dataRoot / "tmp"));  // no staging, so the host never ran
  CHECK(!Exists(ModelsDir(o.dataRoot)));
  o.pth = r / "missing.pth";
  CHECK(ConvertPth(o).status == PthStatus::ReadFailed);
  // same size as the allowlisted one but another hash: still refused
  Put(r / "model.pth", "pretend pytorch weighTs");
  o.pth = r / "model.pth";
  CHECK(ConvertPth(o).status == PthStatus::UnknownPth);
  Drop(r);
}

TEST(missing_python_or_pnnx_or_script_is_reported_not_run) {
  const fs::path r = Scratch("tools");
  const Tables t(r);
  // PATH made empty for this process so a real python/pnnx on the machine cannot interfere
  wchar_t old[32768] = {};
  GetEnvironmentVariableW(L"PATH", old, 32768);
  const fs::path emptyDir = r / "emptypath";
  fs::create_directories(emptyDir);
  SetEnvironmentVariableW(L"PATH", emptyDir.c_str());
  PthOptions o = Opts(r, t, WriteFake(r, 0));
  o.python.clear();
  CHECK(ConvertPth(o).status == PthStatus::NoPython);
  o = Opts(r, t, WriteFake(r, 0));
  o.pnnx = r / "nonexistent-pnnx.exe";
  CHECK(ConvertPth(o).status == PthStatus::NoPnnx);
  // PATH lookup finds an exe in an absolute PATH entry only
  Put(emptyDir / "pnnx.exe", "x");
  CHECK(FindOnPath(L"pnnx") == emptyDir / "pnnx.exe");
  CHECK(FindOnPath(L"nothing-here").empty());
  o = Opts(r, t, WriteFake(r, 10));
  o.script = r / "missing.ps1";
  CHECK(ConvertPth(o).status == PthStatus::NoScript);
  SetEnvironmentVariableW(L"PATH", old);
  CHECK(NothingLeftIn(o.dataRoot / "tmp") || !Exists(o.dataRoot / "tmp"));
  Drop(r);
}

TEST(the_real_script_ships_in_tools_and_documents_its_exit_codes) {
  const fs::path ps1 = fs::path(HP2_SOURCE_DIR) / "tools" / "convert-pth-to-ncnn.ps1";
  CHECK(Exists(ps1) && Exists(fs::path(HP2_SOURCE_DIR) / "tools" / "convert_pth_to_ncnn.py"));
  std::ifstream f(ps1, std::ios::binary);
  const std::string txt((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  CHECK(txt.find(kKnownPth[0].sha256) != std::string::npos);        // the same reference hash as the launcher allowlist
  CHECK(txt.find(kKnownModels[0].bin.sha256) != std::string::npos);  // the pinned outputs it compares with
  CHECK(txt.find(kKnownModels[0].param.sha256) != std::string::npos);
  for (const char* code : {"0  ok", "10 ok", "11 conversion", "3  python", "5  pnnx", "7  pnnx"}) CHECK(txt.find(code) != std::string::npos);
}

MINITEST_MAIN()
