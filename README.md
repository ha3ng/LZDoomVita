# LZDoom for PS Vita — v0.3.2

A port of [LZDoom](https://github.com/drfrag666/gzdoom) 3.88b to the PlayStation Vita,
using SDL2 with the vitaGL backend. LZDoom's original readme is
[README-LZDoom.md](README-LZDoom.md).

![Launcher](docs/vita-launcher-preview.png)

## Status

- **Hardware testing.** Earlier builds run Doom, Doom II, Heretic, Brutal Doom and Brutal Heretic on a Vita.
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
| `cache/png-index.bin` | PNG metadata for faster repeat launches. Rebuilt if missing or corrupt. |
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

Use Up from the first game to reach **Settings**, or Up from the first mod
to reach **Clear all**. Down from the end of a list reaches **Args** or **Run**.
Cross activates the focused control. You can also tap any action, setting,
file or keyboard key. Drag a list to scroll without changing the selection.
The launcher uses Pretendard and supports precomposed Hangul in file names.

### Settings

![Settings](docs/vita-launcher-settings.png)

The launcher checks the sound pack on another core. The sound count and
size appear when the scan finishes. Opening Settings again reuses this result.
The game also reuses the index if the pack size and timestamp still match.

- **Back** returns to the file lists.
- **Build sound cache**: loads the selected game and mods and decodes all of their
  compressed sounds into `cache/sounds.pak`, then returns to the launcher.
  A big mod can take a few minutes the first time. Sounds already in the cache are skipped.
- **Delete sound cache**: removes `cache/sounds.pak`. Tap twice or press Cross twice to confirm.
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
| Triangle | Reload |
| D-pad right | Next weapon |
| D-pad left | Previous weapon |
| D-pad up | Automap |
| D-pad down | Toggle always run |
| Select | Scoreboard |
| Start | Main menu |

In menus, use the D-pad or left stick to move, Cross to accept, Circle to go back
and L/R to change page.

Open *Options > PS Vita Options > Button mapping* and use Left / Right to
change any of the 12 buttons or four front touch corners. Each corner covers
a quarter of the screen width and height. The middle stays inactive.
Touch starts unbound except in Heretic and Hexen, where the bottom left
uses an artifact and Select cycles items. Assign Main menu to another
physical button before changing Start.

Mappings are stored per IWAD filename. Changed settings are saved when
you close the entire in-game menu and again on normal exit. Mods using the same
IWAD share a layout. On first use, the old Triangle and D-pad down defaults
are updated. Use *Options > Customize Controls* for mod-specific actions.

**Gyro aiming:** turn it on in *Options > PS Vita Options*. Turning or tilting the Vita
then turns the view, together with the right stick. It is off by default.
Stick sensitivity is under *Options > Joystick options*.

## Standby and storage

The port requests that the Vita stay awake while starting a game, loading
a level or building the sound cache. Manual standby remains available.
On a suspend notification the port stops issuing new background cache
requests. On resume it checks the display and the cache directory.
An operation already in progress may still finish.

A storage error stops cache and settings writes for the session. If you see
a storage warning, stop playing and check the card before starting another
session. The port keeps the previous `lzdoom.ini` and `launcher.cfg` as
`.bak` files and uses a temporary file when saving. This does not protect
against card failure or guarantee recovery after a forced shutdown.

## Playing smoothly

The Vita's CPU is the limit, especially with Brutal Doom and other big mods.

1. **Build the sound cache before playing a big mod.** Pick the game and mods, then choose
   *Settings > Build sound cache*. Mods like Brutal Doom have many compressed (Ogg/FLAC/MP3)
   sounds. Without the cache, each one is decoded the first time it plays, which causes
   a short stall. Build the cache again after you add or update a mod.
2. **Keep *Preload level textures* on** (the default). Levels take a little longer to load,
   but textures don't stutter in while you play. It also preloads every 3D model texture
   of the mods (broken windows, blood pools, bullet holes).
3. **Check that *Dynamic lights* is off** if big fights get slow. Explosions and muzzle flashes cost
   the most.
4. **Keep *Rippling liquids* off** (the default). The effect is drawn by the CPU.
5. **Close other apps** before starting LZDoom, so it gets as much memory as possible.
6. Turn on **Show FPS counter** under *Options > PS Vita Options* to see what helps.

The port already runs the Vita at its highest clocks (CPU 444 MHz, GPU 222 MHz).

### PS Vita Options

These are in *Options > PS Vita Options* in the game:

| Option | Default | What it does |
|---|---|---|
| Dynamic lights | Off on fresh installs | Turning it off helps most in big explosions. |
| Trim transparent sprite corners | On | Skip fully transparent corners of large translucent sprites in one triangle strip with nearest or bilinear filtering. Disable to compare GPU time. |
| Preload map effects and sounds | On | Start with actors present on the map and explicitly precached classes. Follow static class and sound arguments in state actions, drops, inherited states and random sound groups across loaded mods. Runtime-generated names use normal loading. |
| Preload level textures | On | Uploads a level's textures while it loads, so they don't stutter in later. |
| Cache decoded sounds | On | Allows new writes to `cache/sounds.pak`, including manual cache builds. Existing cached sounds can still play when this is off. |
| Load sprites in background | On | Reads a sprite seen for the first time on another CPU core. The sprite can appear a frame or two late instead of stopping the game. |
| Load sounds in background | On | Reads a sound from `cache/sounds.pak` on another CPU core the first time it plays. The sound can start a few frames late. |
| Rippling liquids | Off | The warped-texture effect. Costly on the Vita's CPU. |
| Gyro aiming | Off | Turning or tilting the Vita turns the view. |
| Gyro sensitivity | 1.0 | At 1.0 the view turns as far as the Vita does. |
| 60 Hz frame pacing | On | Uses the existing r_ticstability setting. Sleeps only for time left before the next draw during uncapped gameplay. |
| Show FPS counter | Off | Saved in the game configuration. The launcher leaves it alone. |
| Cull offscreen sprites | On | Skip offscreen sprites, flat blood pools and wall decals in the main view. Disable to check for missing sprites. |

The map preloader follows up to three levels of actor references and four
direct script calls per state action. It never runs actions to predict their
results. Selection uses the loaded classes and the engine's resolved sprite
and sound tables. The old vita_blastcache setting controls this option.

Optional images require level texture preloading. The loader stops starting
new uploads at 1.5 seconds, 384 images or 11 MiB of estimated RGBA data.
Extra audio reads stop at 0.9 seconds, 48 attempts or 2 MiB of source data.
These estimates exclude driver overhead and decoded audio. Individual reads
can finish after the deadline. See map assets, map sprites and map audio in
lzdoom.log for the actual work performed.

### First and subsequent launches

During texture setup the port records PNG headers for eligible PK3 entries,
keyed by the archive CRC and uncompressed length. The index is limited to
8 MiB and released from memory after setup. Actual pixels and palettes
still come from the original game files. The first launch builds the index.
The sound cache controls do not remove the PNG index.

After returning to the launcher, read `ux0:data/lzdoom/lzdoom-prev.log`.
Compare `Loading to first frame`, `Scripts (ms)`,
`PNG index` and `Sound index` for the same game and mods across two launches.

The 2D title and its menu target 60 Hz while page timers keep the normal
35 Hz game clock. An explicit cl_capfps limit still takes precedence.
After 120 title frames the log reports title FPS and game ticks per second
once per launch, independently of the gameplay statistics command.

### Measuring a heavy mod on Vita

On upgrades, saved lighting settings take precedence. For a speed test, turn
Dynamic lights off, build the sound cache and run `vita_framestats 1`
in the console for this session. Replay the same fight from the same save with the same mod load order.
Keep cold and warmed runs separate. Compare several 300-frame windows from
`ux0:data/lzdoom/lzdoom.log`. Pausing or opening the menu restarts the window.

Each `perf` line reports throughput, mean and 95th percentile frame duration,
and the number of intervals longer than 16667 microseconds. The timings
for game ticks, drawing excluding swap, GPU wait, swap and pacing sleep
are averages in ms. They exclude some input and background work.
The maximum interval and count over 33.33 ms help identify hitches.
The zeroTic and multiTic counts distinguish interpolation frames from
catch-up frames. zeroMean gives the mean interval for interpolation frames.
The paced flag indicates whether pacing was active at the end of the window.
These intervals measure engine frames. Physical scanout timing can differ.
Each summary skips the interval containing its own log write.
The trend fields report process uptime in seconds, map ticks, sampled actor
totals (including stationary actors with indefinite states and corpses),
impact decals and mean translucent draw items. Spawn, texture and sound
counts cover the window. allocKB tracks engine allocations reported by GC,
while spriteKB and pending describe the background sprite reader.
The culled counters count rejected sprite submissions, whole decal wall lists
and individual marks over the window, including repeated views of one object.
Compare the same viewpoint after combat has settled at different times.
These counters exclude some native allocations and do not measure total VRAM.
A 60 fps target allows roughly 16.67 ms per frame. Check p95 and missed
intervals alongside average fps. This build has no measured Vita fps guarantee.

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
- `src/vita/vita_glprof.cpp`, `src/dthinker.cpp`: the measurements behind the developer command `vita_hitchlog`.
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

The launcher font atlas is included. To regenerate it, run
`python3 src/vita/make_launcher_font.py <font-directory>` with Pillow and
the original Pretendard Regular and Bold TTF files.

## License

The launcher glyphs are rendered from Pretendard by Kil Hyung-jin, distributed
under the [SIL Open Font License 1.1](src/vita/Pretendard-LICENSE.txt).


LZDoom for PS Vita uses the same license as LZDoom: GPLv3. See [docs/licenses](docs/licenses).
Doom, Heretic and Hexen game data are not included. Use your own copies or Freedoom.
