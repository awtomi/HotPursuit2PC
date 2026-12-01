# ADR 0032: Memory card backups and speed units

Status: accepted (v0.5.0)

## Context
The memory card is a folder of files (`saves\mc0`); an update, a bad save or a manual edit can lose a career. The PS2 game shows speed in
the unit of its disc region; players expect to choose kph or mph.

## Decision
- **Backups** (launcher, Memory Card page): Back Up Now copies the card to a new backup folder under the data root; Export Backup writes
  a `.zip` the player can keep anywhere; a backup can be restored from the list or from a `.zip` chosen with the system file chooser.
  Backups are plain files: no format to migrate, and the same ignore rules as saves apply (never committed).
- **Speed units**: `[game] speed_units` in `hp2native.ini`: `auto` (the system's region: mph for the United Kingdom and the United States,
  else kph; `units.h`, `HP2_UNITS` overrides for tests), `kph` or `mph`. Applied to the speedometer and menus by the runtime, shared with
  the launcher. Not part of any profile (ADR 0030).

## Consequences
The pure region rule (`PrefersMetricFor`) is unit-tested; the unit is a player preference, not a property of the disc.
