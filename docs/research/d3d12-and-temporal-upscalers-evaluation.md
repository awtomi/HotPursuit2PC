# D3D12 Ultimate + DLSS / FSR / XeSS evaluation (2026-12-12)

Status: research only; nothing implemented. Sources: code analysis of native/src (gs_gpu.cpp 3899 lines, d3d11_present.cpp 1545, gfx_device.h, gs_blend.h, pacing.h) and official vendor pages (items marked [S] came from search snippets only, not full pages).

## Technologies

- DLSS 4.5: 2nd-gen transformer Super Resolution + Dynamic Multi Frame Generation (6x only RTX 50 [S]). Streamline 2.14.16 supports D3D11 and D3D12 (+Vulkan 1.2); SR works on D3D11, Frame Generation needs D3D12 plus motion vectors and engine integration. SR: RTX 20-50. License (NVIDIA RTX SDKs): redistribution inside an app with substantial additional functionality, attribution + NVIDIA marks in credits, notify NVIDIA before commercial release, NVIDIA-GPU systems only. NVIDIA app 'DLSS override' only upgrades games that already integrate DLSS.
- DLSS 5 (announced 2026-03-16): NOT an upscaler; final-stage 'neural rendering' (color + motion vectors in), RTX 50 only [S].
- FSR 4 (now 'FSR Upscaling' 4.1.2, FidelityFX SDK 2.4.0): DX12 and Vulkan only, no D3D11; RX 9000/7000/6000 and some Ryzen iGPUs; needs color, depth, 2D motion vectors, jitter; shipped as signed precompiled DLLs (terms unverified); samples MIT. FSR1 EASU/RCAS (spatial, no motion vectors) likely still portable to D3D11: unverified.
- XeSS 3 (SDK 3.0.2 [S]): SR on DX11/DX12/Vulkan [S]; any GPU with SM 6.4 (DP4a), XMX path on Arc; FG is DX12 and needs XeLL; license terms unverified.

## Port to D3D12: cost/benefit

- ~6000 lines of D3D11 surface, ~65 API sites, global g_dev/g_ctx and shared mutex gfx::Lock(). pacing.h is API-agnostic.
- Benefit to performance ~0: bottleneck is EE/VU1 emulation + GS, draw counts are low. Async compute, DirectStorage, mesh shaders, ray tracing irrelevant.
- Only real benefit: unlock D3D12-only SDKs (FSR 4, Frame Gen).
- Risks: PSO stalls (GS blend/depth/mask keys become full PSOs; pso_seen.bin is a usable precompile list), mid-frame readbacks (ReadDepth for the sun test, render-target-as-texture copies) need fences/barriers, SM5.0 -> DXC migration, losing D3D11 fallback and FL<11 GPUs, validation on 3 vendors, double maintenance.
- Effort (person-days, 1 senior dev): (a) full D3D12 backend 35-60 (XL); (b) D3D11 + bridge only for the upscaler pass (D3D11On12 or shared NT-handle + shared fence) 8-15 (M), +10-20 for motion vectors; (c) own TAAU on D3D11 6-12 (M); Vulkan backend 30-50.

## The real blocker: motion vectors

The game has none; every temporal upscaler and all Frame Gen need depth + motion vectors + jitter. With zero vectors: ghosting on cars/smoke. Depth exists (D32 per target, PS2 Z normalization) but is per-pass, not a clean camera depth; jitter hook Consts.jit (gs_gpu.cpp ~83) exists; UI is composed in the same target as 3D and must be excluded from jitter/upscaling. Camera matrices are not visible (VU1 recomp sees transformed vertices): reconstruct via the R2 plan (camera matrices from RAM). At 4x+ internal resolution (supersampling) a temporal upscaler adds little.

## Recommended path

1. Own TAAU on D3D11 (6-12 d, no licenses) to test whether temporal reconstruction pays off without real MVs.
2. Approximate motion vectors (10-20 d).
3. XeSS-SR or DLSS-SR via Streamline on D3D11 (8-15 d) if 1 proves worthwhile.
4. Full D3D12 only if 3 fails on performance/sync.

FSR 4 and any Frame Generation need D3D12: out of scope until then. Cheap alternative with no MVs: FSR1 EASU+RCAS (spatial).

## To verify before any work

- AMD/Intel DLL license terms.
- FSR1 availability in SDK 2.4.
- XeSS-SR on D3D11 on non-Arc GPUs.
- NVIDIA notification form and attribution requirements.
