# ADR 0048: autosave overwrites without asking

Status: implemented (the owner's decision, 2026-12-23).

## Context
The game's one saver (0x00246138) serves both the Autosave screen and Options > Save/Load. After its look at the card it asks
"Overwrite existing game settings" whenever a save exists, at every autosave too. With autosave on for new players that is one
question after every race. The player's own save by hand should keep it.

## Decision
The runtime clears the guest word "a save exists" (card object +1460) while it serves the card's Close that ends the saver's
look: the game has written the word and not yet read it. It then takes its own first-save path (free space, save). Every check
must hold (`autosave::SkipOverwriteQuestion`, `native/src/autosave_default.h`): the Autosave screen's object (0x00331E08), running,
state "check done", its mark, its own card wrapper, the card class (vtable 0x002AD6E8) and a known ELF. Otherwise nothing is
written and the game asks as before. No code is patched and the code package is unchanged.

The question stays with `HP2_AUTOSAVE_ASK=1` and under the PlayStation 2 Native Edition profile. The runtime reads the profile
from `[launcher] profile` of `launcher.ini` in the data root (the launcher starts the game with that root), as the first-run
autosave default already does.

Rejected: an instruction patch at 0x00246290 (rebuilds every player's package, cannot tell the screens apart); answering the
question with a fake key press; choosing by the saver's mark (saving by hand passes the same mark).

## Consequences
The older save is kept in `saves\_previous` (one generation) and the card as each run found it in `saves\backups` (ADR 0032).
The second card check of the "yes" path is skipped; a card error during the save is still reported by the game.

## Test
`test_memcard` (the rule as a function). The log says `save: autosave overwrites the save without asking` and, whenever a saver
shows the question, `save: the game asks before overwriting (autosave|manual save)`.
