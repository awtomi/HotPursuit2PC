# ADR 0032: Memory card backups and speed units

Status: accepted (v0.5.0)

## Context
The memory card is a folder of files (`saves\mc0`); an update, a bad save or a manual edit can lose a career. The PS2 game shows speed in
the unit of its disc region; players expect to choose kph or mph.

## Decision
- **Backups** (launcher, Memory Card page): Back Up Now copies the card to a new backup folder under the data root; Export Backup writes
  a `.zip` the player can keep anywhere; a backup can be restored from the list or from a `.zip` chosen with the system file chooser.
  Backups are plain files: no format to migrate, and the same ignore rules as saves apply (never committed).
- **Automatic backup per run** (2026-12-23): at the first command of a run that changes a file of the card (the game deletes
  `icon.sys` before it writes the record, so this is taken at the first delete or open for writing) the whole card is copied and
  verified to `saves\backups\<date time> (before saving)`. Restores keep their own `(before restoring)` copies; each kind keeps
  its newest 10. A failed copy is logged and the save goes on. An empty card makes no backup.
- **Speed units**: `[game] speed_units` in `hp2native.ini`: `auto` (the system's region: mph for the United Kingdom and the United States,
  else kph; `units.h`, `HP2_UNITS` overrides for tests), `kph` or `mph`. Applied to the speedometer and menus by the runtime, shared with
  the launcher. Not part of any profile (ADR 0030).

## Consequences
The pure region rule (`PrefersMetricFor`) is unit-tested; the unit is a player preference, not a property of the disc.
