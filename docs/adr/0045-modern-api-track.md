# ADR 0045: Modern graphics API track (experimental, opt-in)

Status: proposed (plan only). Numbering note: ADR 0044 (SPU2 Gaussian interpolation) lives on the local branch `phase2-audio` and is
not on this branch yet; 0045 is used here so the numbers stay unique when the branches meet.

## Context
The native renderer is D3D11.1 with a DXGI flip model (ADR 0013). ADR 0013 already left D3D12 "later, if profiling shows draw
submission is the limit" (lines 22 and 82). `docs/research/d3d12-and-temporal-upscalers-evaluation.md` (2026-12-12) estimated a
full D3D12 backend at 35-60 person-days and found its only real benefit to be unlocking D3D12-only SDKs (FSR4 needs DX12/Vulkan).
The low-end target (Celeron B820, Intel HD Graphics Sandy Bridge: DirectX 10.1, no Vulkan, no D3D12) gets nothing from any of this.

## Decision
Record a "modern API track", all items **opt-in, off by default, improved gradually** as the need appears:
1. **D3D12**, or the newest Direct3D the toolchain supports. Checked on the dev PC (2026-12-20, directory names and header existence only): the
   installed Windows SDK is 10.0.26100.0 (the only version; matches `docs/STATUS.md:183` and ADR 0002:17) and `um\d3d12.h` and `um\d3d11_4.h`
   exist, so D3D12 headers are available with the current toolchain. Newer SDKs or D3D feature headers were not looked for.
2. **A native Vulkan backend.**
3. **DXVK** as an optional D3D11-to-Vulkan layer for the existing D3D11 backend. Open points from the earlier parked idea stay
   UNVERIFIED (hook detector, ALLOW_TEARING behaviour). Nothing is downloaded or bundled by this ADR.

Rules:
- None of these replaces the D3D11 / software / FL10.1 path; they never run on the B820.
- No backend code in waves 2-6 unless the owner says so. No downloads.
- Clean-room: design from public documentation only; no code, shaders or patches from the projects barred in the Phase 2 brief.
- Each item needs its own plan, scope check and owner OK, plus the effort/benefit numbers refreshed from the evaluation above.

## Consequences
- The track is documented and discoverable; nothing changes in the product today.
- Temporal upscalers and frame generation stay out of scope until a backend exists that they can use.
