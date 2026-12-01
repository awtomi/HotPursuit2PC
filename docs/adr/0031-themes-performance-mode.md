# ADR 0031: Launcher themes and Performance Mode

Status: accepted (v0.5.0)

## Context
The launcher's Hot Pursuit 2 look (ADR 0016) is the identity of the port, but some players prefer a plainer or system-like window, and
slow PCs suffer from translucency and animation.

## Decision
`launcher/src/theme.{h,cpp}`: a theme is data. `Apply()` writes colours and shapes into `hp2style::pal / look`; drawing code never checks
the theme name.
- **Game UI Inspired** (default): angled translucent panels, steel strips, the red echo.
- **Simple Game UI**: same colours and accents, flat and clean.
- **System UI**: Windows 11 Fluent-like, neutral surfaces, rounded corners, system accent; Auto follows the system light/dark setting
  (`HP2_SYSTEM_LIGHT=0|1` forces it for pictures and tests).
- **Performance Mode** (independent switch): any theme becomes plain opaque surfaces (no translucency, vignette, shadow or shine) and the
  launcher stops every animation (echo, flash, slideshow, fades).
- `--screenshot` draws every screen in every theme and both modes for visual checks; `HP2_LAUNCHER_LANG=0..5` picks the language.

## Consequences
The in-game menu shares `hp2_style`, so themes can reach it later; the UI Pack manifest (ADR 0027) is the route for third-party art.
