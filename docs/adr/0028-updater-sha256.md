# ADR 0028: Launcher updater with SHA-256 verification

Status: accepted (v0.5.0)

## Context
Players install from GitHub releases and need to learn about new versions without the launcher becoming a tracker or a way to run
unverified code.

## Decision
`launcher/src/updater.{h,cpp}`: one check at launcher start (WinHTTP, `api.github.com/repos/awtomi/HotPursuit2PC/releases/latest`, generic
User-Agent, nothing about the player is sent; `HP2_NO_UPDATE_CHECK=1` turns it off). Drafts and pre-releases are ignored; the tag is compared
with `kVersion`; the asset is the `-setup.exe` if present, else the `-win64.zip`; download URLs must be https.
- Expected SHA-256: the asset's `digest` (`sha256:<hex>`), else the release notes line ``SHA-256 (`<asset>`): `<hex>` ``
  (`tools/package-release.ps1` prints it in exactly that form). The downloaded file is hashed and only an exact match is accepted
  (`VerifySha256`; an empty or malformed expectation never matches).
- The prompt offers Install now / Later / Skip this version. Later asks again at the next start; Skip stores the tag in `launcher.ini`
  (`skippedUpdate`) and stays quiet until a newer tag. A manual check ignores Skip.
- The launcher never replaces itself silently: the player chooses Install now.

## Consequences
Pure parts (version compare, release JSON, hashing) are unit-tested with canned JSON. The SHA-256 section of the release notes is part of
the contract: changing its format breaks the fallback.
