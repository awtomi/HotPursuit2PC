# Disc frontend art: containers, candidates, access rules

Research on the owner's own disc (SLUS-20362), read-only. Names, ids, sizes, formats only: no pixel data. Decoded previews were
written to `.cache/scratch/disc-art/` (untracked) and never leave the machine.

## Containers
- `NFSHP2\ZDIR.BIN` (405 records x 12 B: name hash, first 2048-B sector in ZZDATA.BIN, size) + `ZZDATA.BIN` (3,116,437,504 B).
  There is **no compression flag and no name** in ZDIR: the id is `name_hash("DIR\FILE.EXT")` (hp2/zdir.h); 33 records are empty
  placeholders (size 0), 365 are named by the project's table. Records tile ZZDATA exactly. Compression is per file: `COMP`
  (LZC, `hp2/lzc.h`) streams are the `*.LZC` twins of `*.BUN` bundles (same content).
- Inventory by kind (`hp2assets info`): texture-pack 67, bundle 12, bundle-lzc 81, movie 21, car-geometry 47, strings 8 (FE_*.BIN),
  sound banks 52, music 2, speech-pack 10, replay 36, save-icon 1, placeholder 33, unknown 3.
- Textures live in EA TPK chunks (`0xB0300001`), documented in ADR 0026 (record 0xA4, PSM 0x00 CT32 / 0x13 T8 / 0x14 T4, CT32
  palettes, GS-memory decode). Reader: `hp2/tpk.h`. `hp2assets tpklist <rom>` lists every texture of every TPK.
- FE art is in TPKs only; the "BBGLOGO" and "EALOGO" are **AVI movies**, not textures.

## Where the FE art is (names exact, case-insensitive)
| Entry (ZDIR path / index / sector / size) | TPK textures |
|---|---|
| `GLOBAL\GLOBALB.LZC` (1 / 0 / 311,494; .BUN twin idx 302) | 116, TPK at 0x3D80 of the decompressed stream |
| `FRONTEND\FRONTB.BUN` (21 / 14112 / 14,385,132; .LZC twin idx 19) | 365, TPK at 0x173F00 |
| `FRONTEND\TSELECT.BIN` (22 / 21136 / 20,640,440) | 159, all 512x256 T8 (`TRACK11A`, `TRACK43B_OVERCAST`...: track select photos) |
| `GLOBAL\HUDTEX.BIN` (11) 89; `GLOBAL\DYNTEX.BIN` (2) 19; `GLOBAL\DRIVTEX.BIN` (300) 23; `GLOBAL\INGAMEB.BUN` (60) 121 | HUD / in-game |
| `NFS6.ICO` (20 / 14082 / 61,048) | PS2 3D save icon (magic `00 00 01 00`, 1 animation shape, 0x498 vertices), not 2D art |

Counts by category inside FRONTB: `CARLOGO_*` 54 (832x80 T4 car-name banners), `LOGOTRACK*` 60 (256-416 x128 T4), `*_BADGE` 16
(manufacturer badges, T8 ~104x40-120), `CREDITS_BG1-8` 8 (400x200 T8), `*_BG` 17 in all, `THUMBNAIL_*`/`TN_TRACK*`. Car selection
photos are NOT 2D textures in FRONTB (cars are rendered from `CARS\*`); `TSELECT` holds the track photos.

## Best candidates (verified decodable with the existing TPK decoder)
| Role | Entry : texture | Hash | Size | PSM | GS tex |
|---|---|---|---|---|---|
| (a) title logo "Need for Speed Hot Pursuit 2" (transparent) | `GLOBAL\GLOBALB.LZC` (or `.BUN`) : `NFS_LOGO_ALPHA` (+ `NFS_LOGO_ALPHA_FR`, same size) | C9F75A5B | 296x80 | T8 (0x13) | 512x128 |
| (a2) small red "NFS" mark | `FRONTEND\FRONTB.BUN` : `LOGO_NFS` | 1BB0C2F6 | 64x32 | T4 | 64x32 |
| (b) wide background | `FRONTEND\FRONTB.BUN` : `SPEED_TREE_BG` / `PURSUIT_TREE_BG` (blurred road map, viewed) | 795A0667 / 4C424032 | 512x448 | T8 | 512x512 |
| (b2) | `FLAT_BG` | D63ABD2E | 640x480 | T4 | 1024x512 |
| (c) square emblem for an icon | `MANUFACTURER_LOGO` (round copper medallion with a Lamborghini; viewed) | FF8D9E7C | 256x256 | T8 | 256x256 |
| (c2) | `LOGO_SHERIFF` (64x64 T4), `*_BADGE` | C063AED6 | 64x64 | T4 | 64x64 |
| `SPLASH_SCREEN` | 512x256 CT32 | F9117C29 | decodes to black alpha-only data: not usable as is |

Viewed result: `NFS_LOGO_ALPHA` decoded to a clean 296x80 RGBA: chrome/blue italic "NEED FOR SPEED", "HOT PURSUIT 2" underneath, red/blue
police-light flare behind, transparent background. Palette alpha is GS 0..0x80 (double it for 8-bit alpha).

(d) Black Box / EA logos (list only): `MOVIES\INTRO\BBGLOGO_EN.AVI` (idx 374, sector 1196614, 11,173,888 B), `MOVIES\INTRO\EALOGO_EN|FR|GE|IT|SP|SW.AVI`
(idx 376-381, 3.2-3.8 MB each). Video, not textures; a still would need the movie decoder (not part of this research).

## Finding them at run time on a player's disc
1. Open `<disc>\NFSHP2\ZDIR.BIN`/`ZZDATA.BIN`; look the file up by `name_hash(path)` (never by sector or index: those differ between
   disc variants). Check `size != 0`.
2. Read the extent, LZC-decompress when `is_lzc`, `find_tpks`, then pick the texture by NAME (and hash if wanted).
3. Reader API (`assets-pipeline/include/hp2/discart.h`): `find_record(records, path)`, `decode_texture(file, name)`,
   `load_texture(ZFileset, path, name) -> optional<Image{w,h,rgba}>`. Tests with synthetic containers in `test_assets.cpp`.
4. Linking from the launcher: `launcher/CMakeLists.txt` does not link `hp2assets` today. `add_subdirectory(assets-pipeline)` precedes
   `launcher`, so `target_link_libraries(hp2-frontend PRIVATE hp2assets)` is enough (static lib, bcrypt only, no other deps). Not done here.
5. Dev tools: `hp2assets tpklist <rom> [filter]`, `hp2assets tpkpng <rom> <entry> <texture> <out.png>` (preview, write under `.cache` only).

## Rules
Decode in memory or into the player's own data folder (e.g. `textures\`/`ui-cache\`), only from a disc the player supplies. Never commit
or ship decoded art, never put it in `installer/`, `docs/` or release zips. The launcher must fall back to its own drawn art when no disc is present.
