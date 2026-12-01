# ADR 0030: "PlayStation 2 Native Edition" profile

Status: accepted (v0.5.0)

## Context
Some players want the game as the console showed it, without undoing every enhancement by hand, and want their own settings back
afterwards.

## Decision
Two launcher profiles (`launcher/src/profile.h`, chosen on Home): **Enhanced** (the player's own settings) and **PlayStation 2 Native
Edition**, a fixed set: 4:3, 480p-like 1x internal resolution, 30 fps, no HD textures, no filters, no sharpened text path.
- The rows a profile controls are listed once (`kControlled`, pointers to `ui::Settings` members); they show as locked while the PS2
  profile is active.
- Switching never loses anything: leaving Enhanced keeps the settings in `launcher.ini [profile_enhanced]`; entering it again restores them.
- Not part of a profile, always the player's: language, controls, display mode, v-sync, speed units, renderer, mouse menus, launcher look.
- It is a presentation profile only: same runtime, no emulator-style compatibility layer.

## Consequences
A new graphics option that changes the picture must be added to `kControlled`; the profile round trip is unit-tested.
