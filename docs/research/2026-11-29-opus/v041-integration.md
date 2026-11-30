# v0.4.1 integration (Sonnet integrator)
State at 321e577 (read-only survey): main working copy = native/src/gs.cpp +1 line (HP2_WINDOW_H window clamp) and untracked tools/screens.ps1.
Worktrees: agent-aad869b7ce32a6864 (locked, at 321e577, clean — likely particle agent B); agent-ae21d70fc9ae8de38 (72b6362, OLD, dirty gs_gpu/main/screen_state.h);
agent-a85b909b99daf356b (ef3f857, old); hd-textures-pillarbox-2d06f5 (4d08c8d, old). The three old ones are ancestors of main — ignore/don't merge (`git log 321e577..HEAD` empty).
## Likely conflicts
- gs.cpp / gs_gpu.cpp: seam fixes (A: band/mirror/extension sampling, x=448/64 edges) and particle fix (B: sprite/alpha/texture filter for puffs) both touch the GPU draw path + shaders. Conflict risk HIGH in gs_gpu.cpp draw/sampler setup, MEDIUM in gs.cpp.
- d3d11_present.cpp / gs_scale.h (A only, probably). docs/adr: both may add ADR 0024 -> renumber second to 0025.
- CHANGELOG.md: neither should edit; integrator writes [0.4.1].
## Order
1. Commit A on main (atomic per fix). 2. In B worktree: `git rebase main` (or integrator `git merge --no-ff worktree-agent-aad869b7ce32a6864`). 3. Resolve keeping both; rerun tests.
4. Decide about gs.cpp HP2_WINDOW_H line + tools/screens.ps1: commit as "tools: fixed capture height" if verifier uses them.
## Checklist
- `git status -s` (no ROM/, *.iso, SLUS_*, dumps); `git diff --stat`.
- `pwsh tools/build.ps1 -Preset dev` -> all tests pass (filter: `| Select-String 'error|FAILED|tests passed'`).
- `pwsh tools/build.ps1 -Preset release -NoTest`; copy exe to .cache\native\HotPursuit2Native-test.exe + hash check.
- If native_state.h changed: native-run.ps1 without -NoPackage (regenerate hp2code.dll).
- Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`; no push.
- Hand to verifier: commit hashes + v041-verification.md.
