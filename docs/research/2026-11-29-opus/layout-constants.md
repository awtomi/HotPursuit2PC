# Game 2D layout (Opus static analysis, unverified)
No per-element/per-corner constants; widgets drawn generically from layout data (likely disc resources).
- 0x0010E994 = camera extent, not HUD.
- 2D virtual rect @0x00330180..0x0033018C (x0,y0,x1,y1); x1=0x00330188 (853.33 patch). Default set 0x001417D8 (644x480), init 0x001464D8; set from a0/a1 0x001417B0; projector 0x00141A98.
- Scene/widget draw loop 0x001FA4xx–0x1FA5E8, walks widget list s1+8, draws each via jal 0x001F7978 (also 0x001F8520); switches widget rect vs default. Hook point for per-node anchor offset (node+20→object, byte+40 type 0x20, s1+264 scale). Need node x/y field layout.
- Idea: x0=-106.67,x1=746.67 symmetric expand (no anchoring).
- HUD fn ~0x0010EDC0: 160/20/352 floats (ADR 0015 → 120/264), unknown element, centre-relative 512 space.
- 0x002CFD64 accessed via computed pointer, unresolved.
Disasm 0x100000–0x24A000: scratchpad\all.txt
## Widget nodes (Opus, static)
Scene loop 0x1FA458–0x1FA648: s1+8 widget list, s1+16 2nd list (0x1F8520), s1+24 special node, s1+48 matrix, s1+116 flag, s1+264 scale, s1+1016/1024 rect corners. Draw 0x1F7978 (single caller 0x1FA5A4): node.x = 0x1F7710 leaf: f0=*(float*)(0x0031B240+4*node[+8]) → sw 48(node); node.y = 0x1F7730: (float)(int)node[+28]*gp(-16820). Children node+76 (child obj = elem+8), type byte obj+40 (1/2 width/height fns 0x140D30/0x141448; 0x20 special). Child pos = child.xy+0.5wh-pivot(+64/+68)+node.xy, transformed 0x11B2C0.
Hooks: kNativeHooks native_state.h:64; excluded recomp/tool/main.cpp:874; dispatch native/src/main.cpp Step :2432, handlers :2255-2420. New hook ⇒ regenerate hp2code.dll; hook reimplements fn fully.
Proposed: kHookWidgetX=0x001F7710 (3-instr leaf) + anchor offset ±106.67 in 640/853 space (±64 GS px) by node 4:3 box; check other callers of 0x1F7710; table entries maybe shared/animated. Race HUD likely NOT this system (~0x10EDC0 own constants). Layout loader not found (writers of node+8/+28, table 0x0031B240).
