# LZDoom for PS Vita v0.3.2

This release improves standby handling during loading and protects settings
and caches when storage operations fail.

## What's new

- **Standby during loading.** LZDoom asks the Vita to stay awake while
  starting a game, loading a map or building the sound cache. You can
  still put the system into standby manually.
- **Resume checks.** On a suspend notification, LZDoom pauses background
  cache access. On resume, it checks the display and cache directory
  and reopens sprite files as needed.
- **Loading screen.** The renderer no longer waits indefinitely for the
  loading bar to stop. It releases launcher buffers once the display
  has finished using them.
- **Settings backups.** LZDoom writes settings to a temporary file and
  syncs it before replacing the original. It keeps the previous
  `lzdoom.ini` and `launcher.cfg` as `.bak` files.
- **Storage errors.** If the game detects a card I/O error, it warns you
  and stops cache and settings writes for the session. Failed sound
  cache writes no longer leave the progress bar waiting for missing jobs.
- **Fewer writes.** Turning off *Cache decoded sounds* prevents new sound
  cache writes, including manual builds. Existing cached sounds still
  work. The port also buffers routine log output.

## Known issues

- Standby and resume still need testing on PS Vita hardware. Writes
  already in progress can finish after a suspend notification. Backups
  cannot guarantee recovery after a forced shutdown or card failure.
- If a storage warning appears, settings changes may be lost. Check the
  card before starting another session.

## Updating

Use VitaShell to install `lzdoom_0.3.2.vpk` over your current version.
You can keep your games, mods, saves, settings and existing sound cache
in `ux0:data/lzdoom/`.
