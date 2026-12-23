# LZDoom for PS Vita v0.3.1

This release adds per-game button layouts and four touchscreen buttons.
It also addresses missing sky textures and a crash during screen transitions.

## What's new

- **Per-game button mapping.** Open *Options > PS Vita Options* and select
  *Button mapping* under *Controls*. Use Left and Right to assign actions
  to the 12 physical buttons and four corners of the front touchscreen.
  Each IWAD filename has its own layout. Mods loaded with the same IWAD
  share that layout.
- **New default controls.** Triangle reloads and D-pad Down toggles always
  run. D-pad Left and Right still cycle weapons. In Heretic and Hexen,
  tap the bottom-left corner to use the selected artifact and press Select
  to cycle items. All other touch buttons start unbound.
- **Settings save when you close the menu.** Return to the game to save
  your changes without quitting to the launcher. Moving between submenus
  or closing the menu without changes skips the write.
- **Simpler PS Vita Options.** The two frame logging options are gone.
  *Show FPS counter* is still available under *Display*.
- **Sky rendering fixes.** LZDoom handles maps where both sky layers use
  the same texture and retries texture uploads that failed when GPU memory
  was low.
- **Safer screen transitions.** The renderer copies the screen in strips
  using a 32 KiB buffer. If it cannot capture a frame, it skips that
  transition effect. This addresses a crash when memory was low.

## Known issues

- The sky and screen transition fixes still need confirmation on PS Vita
  hardware.
- Large fights in mods like Brutal Doom can still drop below 60 fps.
  Some effects may stutter the first time they appear.

## Updating

Use VitaShell to install the new VPK over your current version. Your games,
mods, saves and sound cache in `ux0:data/lzdoom/` are kept.

The first time you launch each game, LZDoom updates Triangle and D-pad Down
if they still match the previous defaults. You can change them back in
*Button mapping*. To remap Start, assign *Main menu* to another physical
button first.
