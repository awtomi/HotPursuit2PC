# hp2-disc-probe

Read-only edition probe. It never writes anything except an optional `--out report.txt`.

```
hp2-disc-probe <iso-or-folder> [--out report.txt]
```

Input: a `.iso`/`.bin` image (ISO 9660) or an extracted folder. The text report holds:

- SYSTEM.CNF values (BOOT2, VER, VMODE) and the serial derived from the boot file name.
- The boot ELF: size, SHA-256, header (entry, flags, program headers).
- Size (and SHA-256 when 1 GiB or less) of `NFSHP2/ZDIR.BIN` and `NFSHP2/ZZDATA.BIN`.
- A file list with sizes only (300 lines at most).
- The comparison with the registry `converter/data/edition_profiles.tsv` (serial, elf_sha256, elf_size, name, status), compiled in.
- For a known edition: whether each word the runtime patches (`recomp/include/hp2/patch_guard.h`, `kAllPatchWords`) is the original one, as `found` or `mismatch` (only the 4-byte word compared is printed, on a mismatch).
- `hook scan: not implemented` (instruction-pattern checks of the hooks are out of scope for now).

The report contains names, sizes, hashes and addresses only, never file contents, so it can be shared to ask for support of another edition.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | known edition, every runtime patch word found |
| 3 | known serial but a different executable hash (or a patch word differs) |
| 4 | unknown edition |
| 1 | error (unreadable input, no SYSTEM.CNF, no boot file) |

## Runtime guards

The game runtime identifies its executable by SHA-256 at load. For anything but SLUS_203.62 (NTSC-U v1.00) all runtime patches,
16:9, the screen-name reading and the pad gating are switched off, with a line in `native.log`. Each patch also checks that the
word it replaces is the known original (or its patched value) and is skipped, with one `patch X skipped: unexpected word ...` line, otherwise.
