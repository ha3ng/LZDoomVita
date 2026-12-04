# LZDoom for PS Vita — v0.2.0

A port of [LZDoom](https://github.com/drfrag666/gzdoom) 3.88b to the PlayStation Vita,
using SDL2 with the vitaGL backend. LZDoom's original readme is
[README-LZDoom.md](README-LZDoom.md).

![Launcher](docs/vita-launcher-preview.png)

## Status

- **Runs on a real Vita.** Tested with Doom, Doom II, Heretic, Brutal Doom and Brutal Heretic.
- Rendering uses LZDoom's OpenGL **legacy (fixed-function) path** through vitaGL.
- Sound uses OpenAL Soft, with libsndfile and mpg123 for music and sound files.
- A launcher picks the game and mods. Quitting the game returns to the launcher.
- Networking is untested.

### Known issues

- Heavy mods (Brutal Doom) run below 30 fps in big fights. The first explosion of a kind
  still stutters for a moment: the mod's own game logic and the first load of its effect
  images take most of that time.
- The title screen can hitch while sounds are cached in the background.
  Building the sound cache first avoids this (see [Playing smoothly](#playing-smoothly)).

## Installing

You need:

- A Vita with homebrew enabled (HENkaku / Ensō) and VitaShell.
- `libshacccg.suprx` in `ur0:data/`. vitaGL uses it to compile its shaders on the device.
  If you don't have it, extract it with the ShaRKBR33D tool.
- At least one IWAD (game data) that you own: `doom.wad`, `doom2.wad`, `plutonia.wad`,
  `tnt.wad`, `heretic.wad`, `hexen.wad`, or the free `freedoom1.wad` / `freedoom2.wad`.

Steps:

1. Copy `lzdoom.vpk` to the Vita and install it with VitaShell.
2. Create `ux0:data/lzdoom/` and copy your IWAD(s) into it.
3. Optional: put mods (`.pk3 .wad .zip .pk7 .deh .bex`) in `ux0:data/lzdoom/mods/`.
4. Start LZDoom from the LiveArea. The launcher comes up.

The first start creates the rest of `ux0:data/lzdoom/`:

| Path | What it is |
|---|---|
| `lzdoom.ini` | Engine settings and controls |
| `launcher.cfg` | The launcher's last choice |
| `saves/`, `screenshots/` | Saved games and screenshots |
| `cache/sounds.pak` | Decoded sounds (see below) |
| `lzdoom.log` | Engine output. The two runs before are kept as `lzdoom-prev.log` and `lzdoom-prev2.log` |
| `error.txt` | The last fatal error, if any |

To update, install the new VPK over the old one. Your files in `ux0:data/lzdoom/` are kept.

## Using the launcher

- **GAME (IWAD)**, on the left: pick one game.
- **MODS**, on the right: tick any number. They load in the order you tick them,
  shown by the number in front of each mod.
- **ARGS**: extra command-line arguments, such as `-warp 1 3 -skill 4`.
  Press Circle or tap the box to open an on-screen keyboard.
  The keyboard has buttons for common arguments: `-warp`, `-skill`, `-fast`,
  `-nomonsters`, `-respawn` and `+map`.
  Use "double quotes" around an argument that contains spaces.
- **RUN** starts the game. Your choice, including the arguments, is remembered for next time.

| Button | Action |
|---|---|
| D-pad / left stick | Move |
| L / R (or D-pad left/right) | Switch between the two lists |
| Cross | Select / tick |
| Square | Clear the mods |
| Circle | Edit the arguments |
| Select | Settings |
| Start | Run |

The launcher also works by touch: tap a row to select it, drag a list to scroll,
and tap **RUN** or **SETTINGS**.

### Settings

![Settings](docs/vita-launcher-settings.png)

- **FPS counter**: shows frames per second while you play.
- **Build sound cache**: loads the selected game and mods and decodes all of their
  compressed sounds into `cache/sounds.pak`, then returns to the launcher.
  A big mod can take a few minutes the first time. Sounds already in the cache are skipped.
- **Delete sound cache**: removes `cache/sounds.pak`. Press Cross twice to confirm.
- **Quit LZDoom**: goes back to the LiveArea.

### Skipping the launcher

To start straight into the game with your own options, create
`ux0:data/lzdoom/args.txt` with **one argument per line**. For example:

```
-iwad
doom2.wad
-file
ux0:data/lzdoom/mods/mymod.pk3
```

Lines starting with `#` are ignored. Delete the file to get the launcher back.

## Controls in the game (defaults)

The left stick moves and the right stick looks.

| Button | Action |
|---|---|
| R | Fire |
| L | Alt fire |
| Cross | Jump |
| Circle | Crouch |
| Square | Use (doors, switches) |
| Triangle / D-pad right | Next weapon |
| D-pad left | Previous weapon |
| D-pad up | Automap |
| D-pad down | Reload |
| Select | Scoreboard |
| Start | Main menu |

In menus, use the D-pad or left stick to move, Cross to accept, Circle to go back
and L/R to change page.

You can change the controls in *Options > Customize Controls*.

**Gyro aiming:** turn it on in *Options > PS Vita Options*. Turning or tilting the Vita
then turns the view, together with the right stick. It is off by default.
Stick sensitivity is under *Options > Joystick options*.

## Playing smoothly

The Vita's CPU is the limit, especially with Brutal Doom and other big mods.

1. **Build the sound cache before playing a big mod.** Pick the game and mods, then choose
   *Settings > Build sound cache*. Mods like Brutal Doom have many compressed (Ogg/FLAC/MP3)
   sounds. Without the cache, each one is decoded the first time it plays, which causes
   a short stall. Build the cache again after you add or update a mod.
2. **Keep *Preload level textures* on** (the default). Levels take a little longer to load,
   but textures don't stutter in while you play. It also preloads every 3D model texture
   of the mods (broken windows, blood pools, bullet holes).
3. **Turn *Dynamic lights* off** if big fights get slow. Explosions and muzzle flashes cost
   the most.
4. **Keep *Rippling liquids* off** (the default). The effect is drawn by the CPU.
5. **Close other apps** before starting LZDoom, so it gets as much memory as possible.
6. Turn on the **FPS counter** in the launcher's settings to see what helps.

The port already runs the Vita at its highest clocks (CPU 444 MHz, GPU 222 MHz).

### PS Vita Options

These are in *Options > PS Vita Options* in the game:

| Option | Default | What it does |
|---|---|---|
| Dynamic lights | On | Turning it off helps most in big explosions. |
| Preload level textures | On | Uploads a level's textures while it loads, so they don't stutter in later. |
| Cache decoded sounds | On | Decodes compressed sounds in the background and keeps them in `cache/sounds.pak`, so the first explosion doesn't stall. |
| Load sprites in background | On | Reads a sprite seen for the first time on another CPU core. The sprite can appear a frame or two late instead of stopping the game. |
| Load sounds in background | On | Reads a sound from `cache/sounds.pak` on another CPU core the first time it plays. The sound can start a few frames late. |
| Rippling liquids | Off | The warped-texture effect. Costly on the Vita's CPU. |
| Gyro aiming | Off | Turning or tilting the Vita turns the view. |
| Gyro sensitivity | 1.0 | At 1.0 the view turns as far as the Vita does. |
| Show FPS counter | Off | Same as the launcher's setting. |
| Log slow frames | Off | Writes slow frames to `lzdoom.log`, for bug reports. Costs speed. |

## Building

Install [VitaSDK](https://vitasdk.org), then the libraries:

```
vdpm install vitaGL sdl2_vitagl zlib libjpeg-turbo libpng openal-soft mpg123 \
     libsndfile libogg libvorbis flac vitaShaRK libmathneon
```

Then run `./build-vita.sh`. The VPK ends up in `build-vita/src/lzdoom.vpk`.

The build has two stages. The code generators (lemon, re2c, zipdir) are built for the
host first, then the engine is cross-compiled with the VitaSDK toolchain.

## What the port changes

All Vita changes are marked `[Vita]` in the source.

- `src/vita/`: platform files (paths, start-up, POSIX shims, default controls, LiveArea art).
- `CMakeLists.txt`, `src/CMakeLists.txt`: the Vita build, static linking and VPK packaging.
- `src/posix/sdl/`: Vita start-up in `i_main.cpp`, stick mapping and dead zone in `i_joystick.cpp`.
- `src/gl/system/gl_interface.cpp`: always uses the legacy GL path.
- `src/menu/menu.cpp`: D-pad navigation (SDL reports the D-pad as buttons on the Vita).
- `src/vita/vita_launcher.cpp`: the launcher and loading bar, drawn by the CPU to the display.
- `src/vita/vita_soundcache.cpp`: the decoded-sound cache on the memory card, and the
  background reads of cached sounds (held back in `src/sound/s_sound.cpp`).
- `src/vita/vita_gyro.cpp`: gyro aiming (called from `src/posix/sdl/i_input.cpp`).
- `src/vita/vita_lumpprefetch.cpp`: reads sprite images on another CPU core
  (used from `src/gl/scene/gl_sprite.cpp`).
- `src/vita/vita_glprof.cpp`, `src/dthinker.cpp`: the measurements behind *Log slow frames*.
- `src/zstring.cpp`: appending to a copy of a string no longer changes the original.
- `src/gl/`:
  - texture precaching
  - GPU sync before drawing
  - recovery when GPU memory runs out
  - alpha-only models (scorch marks)
- `src/g_statusbar/sbarinfo_commands.cpp`: centers wide status bars, such as the `STBAR`
  from the Unity re-release.
- `CMakeLists.txt`: builds without `-ffast-math`, which breaks line hit tests (glass, doors).
- Small fixes for GCC 15/newlib (`libraries/gdtoa`, `libraries/lzma`, `src/cmdlib.cpp`, ...).

## License

LZDoom for PS Vita uses the same license as LZDoom: GPLv3. See [docs/licenses](docs/licenses).
Doom, Heretic and Hexen game data are not included. Use your own copies or Freedoom.
