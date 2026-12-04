/*
** vita_system.h
** [Vita] PS Vita platform glue for LZDoom.
**
** This file is part of the Vita port of LZDoom and is distributed under the
** same license as the rest of the program (GPLv3).
*/

#pragma once

// User data: config, IWADs, mods, saves, screenshots, logs.
#define VITA_DATA_DIR "ux0:data/lzdoom/"
// Read-only application bundle: eboot.bin and the engine pk3s.
#define VITA_APP_DIR "app0:/"
// Optional command line, one argument per line (e.g. "-iwad", "doom2.wad").
#define VITA_ARGS_FILE VITA_DATA_DIR "args.txt"
// Last IWAD and mods picked in the launcher.
#define VITA_LAUNCHER_CFG VITA_DATA_DIR "launcher.cfg"
// Which one-time settings migrations have run (see Vita_Init).
#define VITA_SETTINGS_VERSION VITA_DATA_DIR "settings_version"
// Written when the engine stops with a fatal error.
#define VITA_ERROR_FILE VITA_DATA_DIR "error.txt"
#define VITA_MESSAGE_FILE VITA_DATA_DIR "launcher_msg.txt"
// Default controls, executed on first launch only.
#define VITA_DEFAULTS_CFG VITA_APP_DIR "vita_defaults.cfg"

// Called first thing in main(). Raises clocks, creates the data folders,
// redirects stdout/stderr to a log file and, when argc is 1, replaces the
// command line with the contents of VITA_ARGS_FILE.
void Vita_Init(int &argc, char **&argv);

// Called when the engine has shut down. If the game was started from the
// launcher, restarts the app so the launcher comes back; otherwise returns.
void Vita_Exit(int result);

// [Vita] Ends the process right away: waits for the GPU, then restarts into
// the launcher (or exits when the launcher was skipped). Never returns.
// Quitting no longer runs the engine's full shutdown: after a long session
// that teardown (or the exception that triggers it) could die silently and
// drop to LiveArea with the GPU and audio still busy, and the next start
// then rebooted the Vita. The process is replaced anyway.
[[noreturn]] void Vita_QuitProcess(int result);

// A message for the launcher to show at its next start (not an error).
void Vita_SetLauncherMessage(const char *message);

// Flushes everything written so far to the memory card.
void Vita_SyncCard();

// Writes free GPU/CPU memory to the log (vitaGL pools and the newlib heap).
void Vita_LogMemory(const char *when);
// Called after a texture upload; logs it if vitaGL ran out of memory.
bool Vita_CheckTextureUpload(const char *name, int w, int h);	// false: the upload failed
// Set when a texture upload failed; the main loop then frees all textures
// (they are recreated as they are drawn) instead of leaving white surfaces.
extern bool VitaTexMemoryLow;
void Vita_FlushTextures();	// in gl_texture.cpp
// Waits until the GPU has finished the previous frame (in gl_framebuffer.cpp).
void Vita_WaitForGPU();

// Records a fatal error message in the log and in VITA_ERROR_FILE.
void Vita_ShowFatalError(const char *message);

// Writes one line to the log and flushes it. Plain printf() from the Vita
// code did not reach lzdoom.log reliably; use this instead.
void Vita_Log(const char *fmt, ...);

// Writes a progress marker straight to the log (flushed), with the time since
// start. Used to find where a crash happens, since a crash leaves no message.
void Vita_Trace(const char *fmt, ...);

// Hitch profiler: time spent on things that happen the first time they are
// needed (texture decode/upload, sound decode). A frame that takes too long
// is logged with what it spent its time on, and any single item that is slow
// is logged by name.
struct VitaProfCounter
{
	unsigned long long us = 0;
	int count = 0;
};
// Off unless the vita_hitchlog cvar is set: writing the log to the memory
// card is slow enough to cause hitches of its own.
extern bool VitaProfEnabled;
extern VitaProfCounter VitaProfGLDraw, VitaProfGLBuffer, VitaProfIO;	// in vita_glprof.cpp
extern unsigned long long VitaProfIOBytes;
// Parts of the draw: the whole 3D view, BSP walk (making the draw lists),
// sprite setup within it, opaque and translucent drawing, weapon and 2D.
extern VitaProfCounter VitaProfView, VitaProfBSP, VitaProfSprites, VitaProfOpaque, VitaProfTransl, VitaProfEnd2D;
extern int VitaProfTranslItems;
// Translucent pass, split: sorting, and drawing walls, flats, sprites and models (all passes).
extern VitaProfCounter VitaProfTransSort, VitaProfDrawWall, VitaProfDrawFlat, VitaProfDrawSprite, VitaProfDrawModel;
void Vita_HookGLProfiling();
void Vita_ProfSetMainThread();
extern VitaProfCounter VitaProfTexture, VitaProfTexDecode, VitaProfSound, VitaProfTics, VitaProfDraw, VitaProfSwap;
unsigned long long Vita_TimeUS();
// vita_lumpprefetch.cpp: sprite lumps read on another core
void Vita_LumpPrefetchInit();
void Vita_LumpPrefetchShutdown();
void Vita_LumpPrefetchTick();
bool Vita_LumpReady(int lump, bool isNewTexture);
void Vita_ThinkerProfileFrame(bool report);	// in dthinker.cpp
extern int VitaActorsSpawned;
unsigned long long Vita_TimeUS();
struct VitaProfScope
{
	VitaProfCounter &c;
	unsigned long long t;
	VitaProfScope(VitaProfCounter &c) : c(c), t(VitaProfEnabled ? Vita_TimeUS() : 0) {}
	~VitaProfScope() { if (t) { c.us += Vita_TimeUS() - t; c.count++; } }
};
void Vita_ProfItem(VitaProfCounter &c, unsigned long long startUS, const char *kind, const char *name);
void Vita_FrameDone();
// Duration of the last frame in microseconds (always measured).
extern unsigned long long VitaLastFrameUS;

#ifdef __vita__
#define VITA_TRACE(...) Vita_Trace(__VA_ARGS__)
#else
#define VITA_TRACE(...) ((void)0)
#endif
