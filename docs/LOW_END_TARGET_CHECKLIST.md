# Low-end target checklist (Acer Aspire E1-431-2642, Celeron B820)

Status: Wave 2 of the low-end plan. Docs and warn-only checks only; no game code changes yet.
Audit with file:line evidence: `.cache/AUDIT_low-end-target.md` (local, git-ignored).

Legend: **V** = seen in this repo. **S** = cited source (owner-supplied, see Sources). **D** = derived from the architecture
(Sandy Bridge), not confirmed for this exact SKU. **UNVERIFIED** = nobody has checked it on the target.

## 1. Goals
- G1: playable at the lowest settings on the Acer E1-431-2642 (Celeron B820).
- G2: the game exe runs without the launcher, using the settings the launcher saved (portable and installed modes), with a
  classic PC exe name (name decided after the audit: nfshp2.exe, see Decisions).
- Legacy preset: hard 30 FPS (only inside Legacy), 1x, effects off, HD pack off, 128+64 MiB texture caches, CPU level v2.
- Budgets on the 4 GB scenario: working set 700 MB, VRAM 256 MB.

## 2. Target hardware
| Item | Value | Tag |
|---|---|---|
| CPU | Celeron B820, Sandy Bridge, 2C/2T, 1.7 GHz, no Turbo, 35 W, 32 nm | S |
| Cache | L2 512 KB, L3 2 MB | S |
| ISA | SSE4.1, SSE4.2; no AVX | S |
| ISA | no AVX2, BMI1/2, FMA (arrived after Sandy Bridge) | D |
| ISA | POPCNT and the rest of x86-64-v2 | D (UNVERIFIED for this SKU by a primary source) |
| Memory | DDR3-1066/1333, up to 16 GB dual channel (CPU spec) | S |
| Laptop RAM limit | DDR3 SODIMM x2, max 8 GB per Kingston; the owner runs 16 GB with the i5, so 8 GB may be conservative | S |
| Test scenario | 4 GB RAM (simulated via the Windows boot memory limit, owner's manual step) | owner decision |
| iGPU | Intel HD Graphics (Sandy Bridge), 6 unified pipelines, 650-1050 MHz, shared system memory | S |
| iGPU API | DirectX 10.1, Shader Model 4.1, OpenGL 3.1, no OpenCL, no Vulkan (HD 2000/3000 class; the B820's HD Graphics mapped to HD 2000 class by Notebookcheck) | S |
| Driver | no Windows 10 driver from Intel for HD 2000/3000 (2015 statement); Windows 10 inbox driver; HD 3000 is WDDM 1.2 only | S |
| D3D11 device at FL10_1 on the inbox driver | expected to work, untested | UNVERIFIED |
| Compute shaders cs_4_x at FL10_x | optional in the spec, unknown on this GPU | UNVERIFIED |
| Max 2D texture at FL10_x | 8192 (from the feature-level spec) | D |
| Vulkan / D3D12 | not available on this GPU | S |

Reference PC of the owner: i5-3380M, 2C/4T, 2.9/3.6 GHz, 3 MB cache, 35 W, AVX (no AVX2), HD Graphics 4000 (DirectX 11). S.
The iGPU is on the CPU die, so a real B820 test needs the B820 back in the laptop.

## 3. OS floor (decision 12A: Windows 10/11 only)
Neither the B820 nor the i5-3380M is on Microsoft's Windows 11 25H2 supported Intel list (it starts at 8th-gen Core). On this
laptop the supported OS is therefore Windows 10. S.

## 4. Gaps against the target (from the audit; file:line at the audit date)
| # | Gap | Where | Tag |
|---|---|---|---|
| 1 | Device creation asks only FL 11_1 then 11_0, hardware only. A FL10.1 GPU gets no GPU path. | `native/src/d3d11_present.cpp:802-829` | V |
| 2 | Fallback is the software renderer: GDI, original resolution, no F1 menu. About 46 fps on a fast PC (project notes), so 30 fps on a B820 is doubtful. | `d3d11_present.cpp:762-771,833`; `gs.cpp:1032-1050` | V; fps on B820 UNVERIFIED |
| 3 | Shaders are vs/ps/cs_5_0 with SM5-only features. A FL10.1 backend needs new DXBC 4.1 shaders. | `gs_gpu.cpp:133,819,832,955-969,1527` | V |
| 4 | `hp2code.dll` is built for LLVM "x86-64-v3" (AVX2); a no-AVX CPU is expected to fault. | `converter/code/code_builder.cpp:13`; `recomp/include/hp2/package.h:27` | fixed in Wave 3 (level chosen by CPUID at package build, `recomp/include/hp2/cpu_level.h`); the fault itself UNVERIFIED |
| 5 | The game has no CPU feature gate (only the reference engine has one). | `native/src/main.cpp:3367-3381`; `engine/src/translated.cpp:236-249` | fixed in Wave 3 (`CpuBelowPackage` in `native/src/main.cpp`, exit code 7); the reference engine still rejects a v2 package at `engine/src/translated.cpp:238` (not edited) |
| 6 | The game cannot find the disc alone (needs `--rom`; `launcher.ini [disc]` is not read). | `launcher/src/tasks.cpp:263,323`; `native/src/main.cpp:3398` | fixed in Wave 3 (`[game] disc`, `native/src/game_paths.h`) |
| 7 | Log name depends on the exe stem; the installer has no `[InstallDelete]`. | `main.cpp:3422-3423`; `installer/hp2.iss` | log name fixed in Wave 3 (`<exe stem>.log`); `[InstallDelete]` of the old exe done in Wave 5 |
| 8 | First-run defaults are heavy (4x, aniso 16x, FXAA, pack on, 60 fps). | `native/src/overlay.h:15-29` | fixed in Wave 3 (`native/src/first_run.h`) |

## 5. Decisions taken (owner, 2026-12-20)
- 1C: both GPU paths; speed up the software GS first, measure on the B820; build the FL10.1 backend only if software cannot reach 30 fps.
- 2C: `hp2code.dll` CPU level chosen by CPUID when the package is built on the player's PC (v3 where AVX2 exists, v2 otherwise), plus a CPUID gate.
- 3A (+C fallback): the launcher writes `[game] disc` in `hp2native.ini`; if missing the game tries `<data>\disc`, then `<exe>\..\rom`.
- 4B: Legacy is a launcher preset row, auto-picked on weak hardware, saved in the shared ini.
- 5C: hard 30 FPS only inside Legacy. 6A: 700 MB working set / 256 MB VRAM. 7A: skip PGO/O3 for now.
- 8A: exe name nfshp2.exe (driver-profile research is done outside this repo). 9A: `[InstallDelete]` plus the launcher accepting both names for one release.
- 10B: log name `<stem>.log` and the launcher learns it. 11A: F1 menu in the software renderer. 12A: Windows 10/11 only.
- Modern API track (D3D12 / Vulkan / DXVK): experimental, opt-in, off by default, never a replacement for the D3D11 / software / FL10.1 path. See ADR 0045.

## 6. CPUID gate bits (derived from the Intel SDM; D, not re-checked against the manual in this session)
x86-64-v2 needs: CMOV, CX8, FXSR, MMX, SSE, SSE2 (baseline), plus CPUID.01H:ECX SSE3 (bit 0), SSSE3 (bit 9), SSE4.1 (bit 19),
SSE4.2 (bit 20), POPCNT (bit 23), CMPXCHG16B (bit 13); LAHF/SAHF in 64-bit mode: CPUID.80000001H:ECX bit 0.
x86-64-v3 adds: AVX (CPUID.01H:ECX bit 28, with OSXSAVE bit 27 and XCR0 bits 1-2 set via XGETBV), FMA (ECX bit 12),
F16C (ECX bit 29), MOVBE (ECX bit 22), AVX2 (CPUID.07H.0:EBX bit 5), BMI1 (EBX bit 3), BMI2 (EBX bit 8),
LZCNT (CPUID.80000001H:ECX bit 5).
Consequence: the B820 (Sandy Bridge Celeron, no AVX) passes v2 and fails v3; the i5-3380M has AVX but no AVX2, so it also passes v2 and
fails v3. Both machines therefore need the v2 build (derived, UNVERIFIED on hardware).

## 7. Warn-only CI checks
`tools/check-low-end-target.ps1` prints warnings (never fails): fixed `x86-64-v3` CPU level, `/arch:AVX*` flags, no FL10.x in the
feature-level list, no CPU feature gate in `native/src`, and the package CPU field default. It runs as a non-blocking step in
`.github/workflows/ci.yml`. Remove each warning as the matching wave lands.

## 8. Phased order
Wave 2 (this): checklist + warn-only checks + ADR 0045. Wave 3: decouple exe/config (disc key, CPUID gate, log name, first-run
defaults). Wave 4: Legacy preset, software-GS speed-up, B820 measurements, FL10.1 decision. Wave 5: rename to nfshp2.exe (done in code; smoke test pending). Wave 6:
release docs (owner tags and publishes).

## Sources (cited as supplied by the owner; not re-fetched here)
- Notebookcheck Celeron B820: https://www.notebookcheck.net/Intel-Celeron-B820-Notebook-Processor.79673.0.html ; WikiChip: https://en.wikichip.org/wiki/B820
- ISA: https://technical.city/en/cpu/Celeron-B820
- iGPU: https://www.notebookcheck.net/Intel-HD-Graphics-Sandy-Bridge.56667.0.html ; Intel API table: https://www.intel.com/content/www/us/en/support/articles/000005524/graphics.html
- Drivers: https://community.intel.com/t5/Graphics/Intel-HD-Graphics-3000-2000-Sandy-bridge-Windows-10-Graphics/m-p/328384
- RAM: https://kingston.com/en/memory/search/model/78150/acer-aspire-e1-431-series
- i5-3380M: https://www.intel.com/content/www/us/en/products/sku/71256/intel-core-i53380m-processor-3m-cache-up-to-3-60-ghz/specifications.html
- Windows 11 25H2 supported Intel CPUs: https://learn.microsoft.com/en-us/windows-hardware/design/minimum/supported/windows-11-25h2-supported-intel-processors

## 9. Migration note: exe rename (after v0.5.10)
The game exe is now `nfshp2.exe` (was `HotPursuit2Native.exe`). The change moves no player data: saves, `hp2native.ini`,
caches and textures stay where they are (`%LOCALAPPDATA%\HotPursuit2PC` when installed, the folder next to the exe when
portable). Only two things change: the exe name and the game log, now `<exe stem>.log` (`nfshp2.log`; the launcher still reads
an older `native.log` when no new log exists). The installer deletes the old exe (`[InstallDelete]`) and closes both names; the
launcher finds `nfshp2.exe` first and `HotPursuit2Native.exe` for one release, then the old name is dropped.
