// One-sentence descriptions of the F1 menu rows (ADR 0037 addendum). Data-driven: row id -> English text; the text is also the
// i18n.cpp key, so every language is translated there. The card shows the text of the hovered / focused row in its footer strip.
// test_row_help checks that each id has all 6 translations and that every text stays within kMaxChars.
#pragma once
#include <cwchar>

namespace rowhelp {

constexpr int kMaxChars = 110;

struct Entry {
  const wchar_t* id;
  const wchar_t* text;
};

inline constexpr Entry kEntries[] = {
    {L"renderer", L"Software draws on the CPU; GPU is faster and allows the higher resolutions."},
    {L"resolution", L"Internal render size: higher is sharper but needs a stronger graphics card."},
    {L"framerate", L"30 or 60: game speed. Experimental: same frame shown again, speed stays 60; falls back if unsupported."},
    {L"fullscreen", L"Run in a window or fill the whole screen."},
    {L"monitor", L"Shows the game on this monitor. Auto uses the main one; a missing monitor falls back to it."},
    {L"vsync", L"Waits for the screen refresh to avoid tearing; may add a little input delay."},
    {L"filter", L"How the picture is scaled to your screen: sharp bilinear, smooth bilinear or hard pixels."},
    {L"aspect_ratio", L"Picture shape: widescreen 16:9, original 4:3, 4:3 in whole pixels, or stretched to fill."},
    {L"side_bars", L"What fills the empty sides in 4:3: plain black or a blurred copy of the picture edges."},
    {L"hud_edges", L"Moves the on-screen HUD to the edges of a widescreen picture instead of the centre."},
    {L"letterbox_wide", L"Stretches the black letterbox bars of movies to the screen edges in 16:9."},
    {L"anisotropic", L"Keeps textures sharp at steep angles, like the road ahead; higher costs more GPU."},
    {L"hd_textures", L"Uses your generated HD texture pack; Original shows the PS2 textures and keeps the pack on disk."},
    {L"sharpen", L"Adds crispness to the final image; too high can create halos."},
    {L"scanlines", L"Draws faint horizontal lines like an old CRT television."},
    {L"antialiasing", L"FXAA smooths jagged edges with a light post-process filter."},
    {L"master_volume", L"Overall game volume; applies at once."},
    {L"music", L"Volume of the music; applies at once."},
    {L"sound_effects", L"Volume of engines, crashes and other sound effects; applies at once."},
    {L"radio_speech", L"Volume of the police radio and speech; applies at once."},
    {L"controller_layout", L"Button layout of the controller: classic PS2, modern with triggers, or your own mapping."},
    {L"lowres_dust", L"Draws thick dust and smoke at half resolution to keep the frame rate (4x and up)."},
    {L"mouse_menus", L"Lets you point and click in the game's menus with the mouse."},
    {L"deadzone", L"Ignores small stick movements to stop drift; raise it if the car steers by itself."},
    {L"rumble", L"Strength of the controller vibration."},
    {L"language", L"Language of the port's own menus and launcher; the game's text stays in English."},
    {L"show_card", L"Shows the controls card on screen right now."},
    {L"startup_controls", L"Shows a controls card for a few seconds when the game starts."},
    {L"reduce_motion", L"Reduces in-game animations in this menu and keeps 120 FPS at 60; the launcher has its own setting."},
    {L"quit", L"Closes the game and returns to Windows after you confirm."},
    {L"apply", L"Saves the changed settings and applies them to the game. Shortcut from any row: X / F5."},
    {L"back", L"Closes this menu and returns to the game."},
};

inline const wchar_t* Find(const wchar_t* id) {
  if (!id) return nullptr;
  for (const Entry& e : kEntries)
    if (std::wcscmp(e.id, id) == 0) return e.text;
  return nullptr;
}

}  // namespace rowhelp
