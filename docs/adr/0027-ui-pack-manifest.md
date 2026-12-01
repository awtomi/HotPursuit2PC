# ADR 0027: UI Pack manifest

Status: accepted (validator only; rendering hook is the next step)

## Context
Players and artists want to replace the port's own UI art (menus, HUD, button glyphs, fonts, overlays of the launcher and the
in-game UI). Game HD textures (ADR 0018, 0024, 0026) are out of scope. A pack is a folder from outside the project, so it is untrusted
input: it must not be able to read or point anywhere outside itself, and a damaged pack must never leave the player with broken UI.

## Decision
A UI Pack is a folder with `manifest.json` at its root (schema: `docs/ui-pack/uipack.schema.json`, sample: `docs/ui-pack/example/`).
`native/src/uipack.{h,cpp}` reads and validates it; nothing is loaded before the whole pack passes.

Manifest: `format` (1), `id`, `name`, `version`, `author`, `license`, `compatibility.game|launcher {min, max?}` (x.y.z) and `art`:
a list of `{path, sha256, size, scale}`.

Validation order (first failure aborts, reason returned, built-in art stays):
1. Manifest size <= 1 MiB; strict JSON (no duplicate keys, no trailing text, integers only, depth <= 16).
2. Fields and types; `id` lowercase `[a-z0-9._-]`; versions `x.y.z`; <= 4096 entries; no duplicate paths (case-insensitive).
3. Compatibility: running game and launcher versions inside the declared ranges.
4. Paths: relative, forward slashes, no `..`/`.`/empty segment, no `:` or backslash (so no drive letters or absolute paths), extension
   png/dds/ttf/otf; then the resolved file must stay under the pack folder and be a plain file (symlinks are rejected).
5. Declared size equals the file size (cheap), for all entries, before any hashing.
6. SHA-256 (BCrypt) of every file equals the manifest.

No external dependencies: the JSON reader is local to `uipack.cpp` (the launcher updater's reader is ad hoc for GitHub responses and
lives in another binary; sharing it would need restructuring). The SHA-256 helper has the same shape as `updater.h` `Sha256File`.

## SSD hygiene
- Validation is read-only: zero disk writes on success or failure. A pack whose hashes match is used in place, never copied or re-encoded.
- Anything derived from a pack (prepared textures) is written only if absent or stale, like ADR 0024.
- A pack replaced by a newer version is archived to `_to_delete`, never deleted. Rejected packs are left untouched.

## Next step
Hook the validated manifest into the art loaders: UI art lookup by `path` before the built-in asset, per-entry `scale` feeding the mode-3
UI art sampler (`UiArtSample`). Until then the validator is inert and the built-in art is always used.
