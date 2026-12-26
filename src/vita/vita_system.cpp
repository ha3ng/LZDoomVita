/*
** vita_system.cpp
** [Vita] PS Vita platform glue for LZDoom.
**
** This file is part of the Vita port of LZDoom and is distributed under the
** same license as the rest of the program (GPLv3).
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <vector>
#include <exception>
#include <string>

#include <psp2/kernel/processmgr.h>
#include <psp2/power.h>
#include <psp2/apputil.h>
#include <psp2/appmgr.h>

#include "vita_system.h"
#include "vita_launcher.h"
#include "vita_soundcache.h"
#include <psp2/io/fcntl.h>
#include <malloc.h>
#include <vitaGL.h>
#include <stdarg.h>
#include <psp2/kernel/threadmgr.h>

// Memory layout. The Vita gives a homebrew app roughly 365 MB of user RAM
// (plus CDRAM, which vitaGL manages itself). vitaGL takes its texture pool
// out of what the newlib heap leaves free. With 256 MB of heap, Brutal Doom
// used 108 MB of it while vitaGL had only ~50 MB left for new textures after
// loading E1M1, and textures that did not fit came out white or black. 192 MB
// was too little the other way: Brutal Doom ran out of heap during play.
// The log shows the heap's peak use, to tune this from real numbers.
extern "C" {
	int _newlib_heap_size_user = 224 * 1024 * 1024;
	// ZScript and the renderer recurse deeply; the default 256 KB is not enough.
	unsigned int sceUserMainThreadStackSize = 8 * 1024 * 1024;
	// Stack for every pthread/std::thread (VitaSDK's default is only 32 KB).
	// The music synths and OpenAL's mixer keep large buffers on the stack.
	unsigned int _pthread_stack_default_user = 1 * 1024 * 1024;
}

#include "vita_guard.h"
#include <atomic>
#include <errno.h>
#include <psp2/io/stat.h>
#include <psp2/display.h>

namespace
{
std::atomic<bool> cardFailed{false}, startupActive{false};
std::atomic<int> loadDepth{0};
std::atomic<unsigned> suspended{0}, resumeGeneration{0}, checkedGeneration{0};

int PowerEvent(int, int, int flags, void *)
{
	// A foreground switch and a system sleep may overlap.
	unsigned mask = suspended.load();
	if (flags & SCE_POWER_CB_APP_SUSPEND) mask |= 1;
	if (flags & SCE_POWER_CB_SYSTEM_SUSPEND) mask |= 2;
	if (flags & SCE_POWER_CB_APP_RESUME) mask &= ~1u;
	if (flags & SCE_POWER_CB_SYSTEM_RESUME) mask &= ~2u;
	if (flags & (SCE_POWER_CB_SYSTEM_RESUME | SCE_POWER_CB_APP_RESUME))
		++resumeGeneration;
	suspended = mask;
	return 0;
}

int PowerMonitor(SceSize, void *)
{
	int cb = sceKernelCreateCallback("LZDoom power", 0, PowerEvent, nullptr);
	if (cb < 0 || scePowerRegisterCallback(cb) < 0)
		Vita_Log("Power notifications unavailable");
	for (;;)
	{
		sceKernelDelayThreadCB(500000);
		if (suspended.load()) continue;
		unsigned generation = resumeGeneration.load();
		if (generation != checkedGeneration.load())
		{
			// A brief delay is possible between the power event and scanout.
			// Keep servicing callbacks and bound the display probe.
			for (int i = 0; i < 25 && !suspended && generation == resumeGeneration; ++i)
			{
				SceDisplayFrameBuf fb = {};
				fb.size = sizeof fb;
				if (sceDisplayGetFrameBuf(&fb, SCE_DISPLAY_SETBUF_IMMEDIATE) >= 0 && fb.base) break;
				sceKernelDelayThreadCB(10000);
			}
			if (suspended || generation != resumeGeneration) continue;
			SceIoStat st = {};
			if (sceIoGetstat(VITA_DATA_DIR "cache", &st) < 0) Vita_CardError();
			checkedGeneration = generation;
		}
		if (startupActive || loadDepth > 0)
			sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
	}
}
}

void Vita_StartPowerMonitor()
{
	// Dedicated callback thread, independent of SDL event polling and VBlank.
	int id = sceKernelCreateThread("LZDoom standby", PowerMonitor,
		sceKernelGetThreadCurrentPriority(), 65536, 0, 0, nullptr);
	if (id < 0 || sceKernelStartThread(id, 0, nullptr) < 0)
		Vita_Log("Standby monitor unavailable");
}

void Vita_LoadActivity(int delta)
{
	loadDepth += delta;
	if (delta > 0) sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
}

void Vita_SetStartup(bool active)
{
	startupActive = active;
	if (active) sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
}

bool Vita_Paused()
{
	return suspended.load() || checkedGeneration.load() != resumeGeneration.load();
}

unsigned Vita_ResumeGeneration() { return resumeGeneration.load(); }
bool Vita_CardOK() { return !cardFailed.load(); }
void Vita_CardError() { cardFailed = true; }
bool Vita_CanWrite() { return !Vita_Paused() && Vita_CardOK(); }

// Keep the last complete settings file until the new contents are synced.
// A failed promotion leaves .bak readable on the next launch.
void Vita_RecoverSettings(const char *path)
{
	if (!Vita_CanWrite()) return;
	struct stat st;
	if (!stat(path, &st)) return;
	if (errno != ENOENT) { Vita_CardError(); return; }
	std::string backup = std::string(path) + ".bak";
	// A deliberate removal of a config must not revive a stale backup.
	if (stat((std::string(path) + ".tmp").c_str(), &st))
	{
		if (errno != ENOENT) Vita_CardError();
		return;
	}
	if (stat(backup.c_str(), &st))
	{
		if (errno != ENOENT) Vita_CardError();
		return;
	}
	if (rename(backup.c_str(), path)) Vita_CardError();
}

bool Vita_CommitFile(const char *path, const void *data, size_t size,
	const void *tail, size_t tailSize)
{
	if (!Vita_CanWrite()) return false;
	VitaLoadScope saving;
	unsigned generation = Vita_ResumeGeneration();
	auto ready = [&]() { return Vita_CanWrite() && generation == Vita_ResumeGeneration(); };
	auto fail = []() { Vita_CardError(); return false; };
	std::string tmp = std::string(path) + ".tmp", bak = std::string(path) + ".bak";
	int fd = sceIoOpen(tmp.c_str(), SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
	if (fd < 0) return fail();
	bool ok = !size || sceIoWrite(fd, data, size) == (int)size;
	if (ok && tailSize)
	{
		if (!ready()) { sceIoClose(fd); return false; }
		ok = sceIoWrite(fd, tail, tailSize) == (int)tailSize;
	}
	if (ok) ok = sceIoSyncByFd(fd, 0) >= 0;
	if (sceIoClose(fd) < 0 || !ok) return fail();
	if (!ready()) return false;

	struct stat st;
	if (stat(path, &st) == 0)
	{
		if (stat(bak.c_str(), &st) == 0)
		{
			if (remove(bak.c_str())) return fail();
		}
		else if (errno != ENOENT) return fail();
		if (!ready()) return false;
		if (rename(path, bak.c_str())) return fail();
	}
	else if (errno != ENOENT) return fail();
	// Finish the short rename pair even if a suspend notification arrived.
	if (rename(tmp.c_str(), path))
	{
		rename(bak.c_str(), path);
		return fail();
	}
	if (sceIoSync("ux0:", 0) < 0) return fail();
	return true;
}

static void MakeDir(const char *path)
{
	mkdir(path, 0777);
}

static bool StartedFromLauncher = false;

static std::vector<std::string> VitaArgStrings;
static std::vector<char *> VitaArgv;

static void LoadArgsFile(int &argc, char **&argv)
{
	FILE *f = fopen(VITA_ARGS_FILE, "r");
	if (f == nullptr) return;

	VitaArgStrings.clear();
	VitaArgStrings.push_back(argc > 0 ? argv[0] : "app0:/eboot.bin");

	char line[1024];
	while (fgets(line, sizeof(line), f))
	{
		// One argument per line, so paths with spaces need no quoting.
		size_t len = strlen(line);
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t'))
			line[--len] = '\0';
		char *start = line;
		while (*start == ' ' || *start == '\t') start++;
		if (*start == '\0' || *start == '#') continue;
		VitaArgStrings.push_back(start);
	}
	fclose(f);

	VitaArgv.clear();
	for (auto &s : VitaArgStrings) VitaArgv.push_back(&s[0]);
	VitaArgv.push_back(nullptr);
	argc = (int)VitaArgStrings.size();
	argv = VitaArgv.data();
}

void Vita_Log(const char *fmt, ...)
{
	if (!Vita_CanWrite()) return;
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stdout, fmt, ap);
	va_end(ap);
	fputc('\n', stdout);
	if (ferror(stdout)) Vita_CardError();
}

void Vita_Trace(const char *fmt, ...)
{
	if (!Vita_CanWrite()) return;
	static SceUInt64 start = 0;
	SceUInt64 now = sceKernelGetProcessTimeWide();
	if (start == 0) start = now;
	fprintf(stdout, "[vita %8.3f] ", (now - start) / 1000000.0);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stdout, fmt, ap);
	va_end(ap);
	fputc('\n', stdout);
	fflush(stdout);
}

bool VitaProfEnabled = false;
bool VitaTexMemoryLow = false;
unsigned long long VitaLastFrameUS = 0;
VitaProfCounter VitaProfTexture, VitaProfTexDecode, VitaProfSound, VitaProfTics, VitaProfDraw, VitaProfSwap;

#include <map>
#include <algorithm>
static std::map<std::string, int> VitaTexCreates;	// texture name -> times created

unsigned long long Vita_TimeUS()
{
	return sceKernelGetProcessTimeWide();
}

static int VitaProfLines = 0;			// keep the log from growing without bound
static const int VitaProfMaxLines = 4000;	// a level load alone can log several hundred

void Vita_ProfItem(VitaProfCounter &c, unsigned long long startUS, const char *kind, const char *name)
{
	unsigned long long us = Vita_TimeUS() - startUS;
	c.us += us;
	c.count++;
	if (us >= 2000 && (&c == &VitaProfSound || &c == &VitaProfTexture))
	{
		extern void Vita_NoteAsset(bool, unsigned long long, const char *);
		Vita_NoteAsset(&c == &VitaProfSound, us, name);
	}
	if (!VitaProfEnabled) return;
	if (&c == &VitaProfTexture && name)
	{
		// The same texture built over and over means something keeps
		// invalidating it (warped/animated in software, or a translation).
		int n = ++VitaTexCreates[name];
		if ((n == 5 || n == 100 || n == 1000) && VitaProfLines < VitaProfMaxLines)
		{
			VitaProfLines++;
			Vita_Trace("texture rebuilt %d times: %s (last %.1f ms)", n, name, us / 1000.0);
		}
	}
	if (us >= 8000 && VitaProfLines < VitaProfMaxLines)
	{
		VitaProfLines++;
		Vita_Trace("slow %s: %.1f ms  %s", kind, us / 1000.0, name ? name : "?");
	}
}

void Vita_FrameDone()
{
	static unsigned long long last = 0;
	unsigned long long now = Vita_TimeUS();
	unsigned long long frame = last ? now - last : 0;
	last = now;
	VitaLastFrameUS = frame;
	// mallinfo walks tens of thousands of free blocks on modded maps.
	// Sample at level boundaries, or explicitly during hitch profiling.
	static unsigned long long lastPeakCheck = 0;
	if (VitaProfEnabled && now - lastPeakCheck > 10000000ull)
	{
		lastPeakCheck = now;
		Vita_LogMemory("playing");
	}
	bool vitaHitch = VitaProfEnabled && frame >= 50000 && VitaProfLines < VitaProfMaxLines;
	if (vitaHitch)
	{
		VitaProfLines++;
		Vita_Trace("hitch: frame %.1f ms = tics %.1f + draw %.1f + GPU wait %.1f | textures %d (%.1f ms, decode %.1f) | sounds %d (%.1f ms)",
			frame / 1000.0,
			VitaProfTics.us / 1000.0, VitaProfDraw.us / 1000.0, VitaProfSwap.us / 1000.0,
			VitaProfTexture.count, VitaProfTexture.us / 1000.0, VitaProfTexDecode.us / 1000.0,
			VitaProfSound.count, VitaProfSound.us / 1000.0);
		Vita_Trace("  draw calls %d (%.1f ms), buffer uploads %d (%.1f ms) | card reads %d (%.1f ms, %.0f KB)",
			VitaProfGLDraw.count, VitaProfGLDraw.us / 1000.0, VitaProfGLBuffer.count, VitaProfGLBuffer.us / 1000.0,
			VitaProfIO.count, VitaProfIO.us / 1000.0, VitaProfIOBytes / 1024.0);
		Vita_Trace("  draw parts: 3D view %.1f = BSP %.1f (sprites %.1f, %d) + opaque %.1f + translucent %.1f (%d items) + weapon/2D %.1f | outside 3D view %.1f",
			VitaProfView.us / 1000.0, VitaProfBSP.us / 1000.0, VitaProfSprites.us / 1000.0, VitaProfSprites.count,
			VitaProfOpaque.us / 1000.0, VitaProfTransl.us / 1000.0, VitaProfTranslItems, VitaProfEnd2D.us / 1000.0,
			(VitaProfDraw.us > VitaProfView.us ? VitaProfDraw.us - VitaProfView.us : 0) / 1000.0);
		Vita_Trace("  draw items: sort %.1f | walls %.1f (%d), flats %.1f (%d), sprites %.1f (%d) of which models %.1f (%d)",
			VitaProfTransSort.us / 1000.0, VitaProfDrawWall.us / 1000.0, VitaProfDrawWall.count, VitaProfDrawFlat.us / 1000.0, VitaProfDrawFlat.count,
			VitaProfDrawSprite.us / 1000.0, VitaProfDrawSprite.count, VitaProfDrawModel.us / 1000.0, VitaProfDrawModel.count);
	}
	VitaProfTransSort = VitaProfDrawWall = VitaProfDrawFlat = VitaProfDrawSprite = VitaProfDrawModel = VitaProfCounter();
	VitaProfView = VitaProfBSP = VitaProfSprites = VitaProfOpaque = VitaProfTransl = VitaProfEnd2D = VitaProfCounter();
	VitaProfTranslItems = 0;
	VitaProfGLDraw = VitaProfCounter();
	VitaProfGLBuffer = VitaProfCounter();
	VitaProfIO = VitaProfCounter();
	VitaProfIOBytes = 0;
	Vita_ThinkerProfileFrame(vitaHitch);	// logs the costly actor classes of a slow frame
	// Writing the log line takes time too; do not count it against the next frame.
	last = Vita_TimeUS();
	VitaProfTexture = VitaProfCounter();
	VitaProfTexDecode = VitaProfCounter();
	VitaProfSound = VitaProfCounter();
	VitaProfTics = VitaProfCounter();
	VitaProfDraw = VitaProfCounter();
	VitaProfSwap = VitaProfCounter();
}

static double MB(size_t bytes) { return bytes / (1024.0 * 1024.0); }

static size_t VitaHeapPeak = 0;

void Vita_LogMemory(const char *when)
{
	// Only the engine heap is measured. vglMemFree() walks vitaGL's memory
	// pools without a lock while vitaGL's garbage-collector thread frees
	// textures in them; called at the end of a level's texture precache
	// (when that thread is busiest) it crashed the game. Pool sizes are fixed
	// at start-up and safe to read.
	struct mallinfo mi = mallinfo();
	if ((size_t)mi.uordblks > VitaHeapPeak) VitaHeapPeak = mi.uordblks;
	// arena: taken from the heap so far; free: holes inside it; top: the
	// unbroken free space at its end (a big block can only come from there
	// or a hole as large).
	Vita_Log("Memory (%s): heap used %.1f (sampled peak %.1f) of %.1f MB, arena %.1f, free %.1f in %d holes, top %.1f; GPU pools VRAM %.1f, RAM %.1f, phycont %.1f MB",
		when, MB(mi.uordblks), MB(VitaHeapPeak), MB(_newlib_heap_size_user),
		MB(mi.arena), MB(mi.fordblks), (int)mi.ordblks, MB(mi.keepcost),
		MB(vglMemTotal(VGL_MEM_VRAM)), MB(vglMemTotal(VGL_MEM_RAM)), MB(vglMemTotal(VGL_MEM_PHYCONT)));
}

bool Vita_CheckTextureUpload(const char *name, int w, int h)
{
	static int reported = 0;
	GLenum err = glGetError();
	if (err == GL_NO_ERROR) return true;
	VitaTexMemoryLow = true;	// the main loop frees textures at the end of the frame
	if (reported < 20)
	{
		reported++;
		Vita_Log("Texture upload FAILED (GL error 0x%04x): %s %dx%d", err, name ? name : "?", w, h);
		Vita_LogMemory("texture upload failed");
	}
	return false;
}

void Vita_ShowFatalError(const char *message)
{
	fflush(stdout);
	fprintf(stderr, "\n*** FATAL ERROR ***\n%s\n", message ? message : "(no message)");
	fflush(stderr);

	// Also on its own, so it is easy to find on the memory card.
	if (!Vita_CanWrite()) return;
	FILE *f = fopen(VITA_ERROR_FILE, "w");
	if (f)
	{
		fprintf(f, "%s\n", message ? message : "(no message)");
		fclose(f);
	}
}

void Vita_Exit(int result)
{
	fflush(stdout);
	fflush(stderr);
	if (!StartedFromLauncher) return;

	// Start over from a clean process: that is the launcher again.
	Vita_Log("Returning to the launcher (exit code %d)", result);
	fflush(stdout);
	sceAppMgrLoadExec("app0:eboot.bin", nullptr, nullptr);
}

void Vita_SetLauncherMessage(const char *message)
{
	if (!Vita_CanWrite()) return;
	if (FILE *f = fopen(VITA_MESSAGE_FILE, "w"))
	{
		fprintf(f, "%s\n", message);
		fclose(f);
	}
}

static std::string ReadMessageFile(const char *path)
{
	std::string text;
	if (FILE *f = fopen(path, "r"))
	{
		char buf[512];
		size_t n = fread(buf, 1, sizeof(buf) - 1, f);
		buf[n] = 0;
		fclose(f);
		text = buf;
		while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
			text.pop_back();
		remove(path);
	}
	return text;
}

void Vita_SyncCard()
{
	if (Vita_CanWrite() && sceIoSync("ux0:", 0) < 0) Vita_CardError();
}

static void QuitProcess(int result, bool stopWorkers)
{
	static bool quitting = false;
	if (!quitting)
	{
		quitting = true;
		Vita_WaitForGPU();
		// Let a sound cache write in progress finish, then make sure everything
		// written (settings, cache, log) is on the card before the process goes.
		if (stopWorkers) { Vita_LumpPrefetchShutdown(); VitaSndCache_Shutdown(); }
		fflush(stdout);
		Vita_SyncCard();
	}
	if (StartedFromLauncher && Vita_CardOK())
	{
		Vita_Log("Returning to the launcher (exit code %d)", result);
		fflush(stdout);
		int err = sceAppMgrLoadExec("app0:eboot.bin", nullptr, nullptr);
		Vita_Log("sceAppMgrLoadExec failed: 0x%08X", (unsigned)err);
	}
	else
	{
		Vita_Log("Exiting (exit code %d)", result);
	}
	fflush(stdout);
	sceKernelExitProcess(result);
	for (;;) sceKernelDelayThread(1000000);
}

[[noreturn]] void Vita_QuitProcess(int result)
{
	QuitProcess(result, true);
	for (;;) sceKernelDelayThread(1000000);
}

// A C++ exception that could not be delivered ends up here. The default
// handler aborts without a word or a crash dump.
static void Vita_Terminate()
{
	const char *what = "unknown";
	try
	{
		if (std::exception_ptr e = std::current_exception()) std::rethrow_exception(e);
		what = "no active exception";
	}
	catch (const std::exception &e) { what = e.what(); }
	catch (...) { what = "non-standard exception"; }
	Vita_Log("std::terminate: %s", what);
	Vita_ShowFatalError("The engine stopped unexpectedly (std::terminate). See lzdoom.log.");
	// This may run on the sound cache's own thread: don't wait for it.
	QuitProcess(-1, false);
}

void Vita_Init(int &argc, char **&argv)
{
	Vita_ProfSetMainThread();
	std::set_terminate(Vita_Terminate);

	// Full speed: 444 MHz CPU, 222 MHz bus/GPU, 166 MHz GPU crossbar.
	scePowerSetArmClockFrequency(444);
	scePowerSetBusClockFrequency(222);
	scePowerSetGpuClockFrequency(222);
	scePowerSetGpuXbarClockFrequency(166);

	SceAppUtilInitParam initParam = {};
	SceAppUtilBootParam bootParam = {};
	sceAppUtilInit(&initParam, &bootParam);

	MakeDir("ux0:data");
	MakeDir(VITA_DATA_DIR);
	MakeDir(VITA_DATA_DIR "mods");
	MakeDir(VITA_DATA_DIR "cache");
	Vita_RecoverSettings(VITA_LAUNCHER_CFG);
	Vita_RecoverSettings(VITA_DATA_DIR "lzdoom.ini");

	// There is no console to print to; keep the engine's output in a log.
	// Truncate once, then open both streams in append mode: with two separate
	// handles every write must go to the current end of file, otherwise one
	// stream overwrites what the other wrote (that hid the fatal errors).
	//
	// Quitting a game restarts the app to bring the launcher back, so keep the
	// previous run's log (the game session) as lzdoom-prev.log instead of
	// wiping it. An empty log (a run that only showed the launcher) is not
	// worth keeping and would push out the useful one.
	struct stat logStat;
	if (stat(VITA_DATA_DIR "lzdoom.log", &logStat) == 0 && logStat.st_size > 0)
	{
		// Two older runs are kept: after a crash, the app is often started
		// and quit once more before anyone looks at the logs.
		remove(VITA_DATA_DIR "lzdoom-prev2.log");
		rename(VITA_DATA_DIR "lzdoom-prev.log", VITA_DATA_DIR "lzdoom-prev2.log");
		rename(VITA_DATA_DIR "lzdoom.log", VITA_DATA_DIR "lzdoom-prev.log");
	}
	FILE *trunc = fopen(VITA_DATA_DIR "lzdoom.log", "w");
	if (trunc) fclose(trunc);

	// The previous run's fatal error, shown in the launcher.
	std::string lastError = ReadMessageFile(VITA_ERROR_FILE);
	std::string message = ReadMessageFile(VITA_MESSAGE_FILE);
	freopen(VITA_DATA_DIR "lzdoom.log", "a", stdout);
	freopen(VITA_DATA_DIR "lzdoom.log", "a", stderr);
	static char outputBuffer[8192];
	setvbuf(stdout, outputBuffer, _IOFBF, sizeof outputBuffer);
	setvbuf(stderr, nullptr, _IONBF, 0);
	Vita_StartPowerMonitor();
	Vita_Log("LZDoom for PS Vita v%s", VITA_PORT_VERSION);

	if (argc <= 1)
	{
		struct stat argsStat;
		if (stat(VITA_ARGS_FILE, &argsStat) == 0)
		{
			// A hand-written command line skips the launcher.
			LoadArgsFile(argc, argv);
		}
		else
		{
			std::vector<std::string> chosen;
			if (!Vita_RunLauncher(chosen, lastError, message))
			{
				sceKernelExitProcess(0);
			}
			StartedFromLauncher = true;
			VitaArgStrings.clear();
			VitaArgStrings.push_back(argc > 0 ? argv[0] : "app0:/eboot.bin");
			for (auto &a : chosen) VitaArgStrings.push_back(a);
			VitaArgv.clear();
			for (auto &s : VitaArgStrings) VitaArgv.push_back(&s[0]);
			VitaArgv.push_back(nullptr);
			argc = (int)VitaArgStrings.size();
			argv = VitaArgv.data();
		}
	}

	Vita_SetStartup(true);
	// First launch: no config yet, so apply the Vita control defaults. The
	// engine saves them into lzdoom.ini on exit and never runs this again.
	bool saveVersion = true;
	struct stat st;
	if (stat(VITA_DATA_DIR "lzdoom.ini", &st) != 0)
	{
		if (VitaArgStrings.empty())
		{
			for (int i = 0; i < argc; i++) VitaArgStrings.push_back(argv[i]);
			if (VitaArgStrings.empty()) VitaArgStrings.push_back("app0:/eboot.bin");
		}
		VitaArgStrings.push_back("+exec");
		VitaArgStrings.push_back(VITA_DEFAULTS_CFG);
		VitaArgv.clear();
		for (auto &s : VitaArgStrings) VitaArgv.push_back(&s[0]);
		VitaArgv.push_back(nullptr);
		argc = (int)VitaArgStrings.size();
		argv = VitaArgv.data();
	}
	else
	{
		// One-time changes to settings an older build already saved. Each
		// step runs once; the version reached is kept in VITA_SETTINGS_VERSION.
		int version = 0;
		if (FILE *vf = fopen(VITA_SETTINGS_VERSION, "r"))
		{
			if (fscanf(vf, "%d", &version) != 1) version = 0;
			fclose(vf);
		}
		saveVersion = version < 1;
		std::vector<std::string> changes;
		if (version < 1)
		{
			// Builds before this saved gl_precache=false (the PC default).
			changes.push_back("+gl_precache");
			changes.push_back("1");
		}
		if (!changes.empty())
		{
			if (VitaArgStrings.empty())
			{
				for (int i = 0; i < argc; i++) VitaArgStrings.push_back(argv[i]);
				if (VitaArgStrings.empty()) VitaArgStrings.push_back("app0:/eboot.bin");
			}
			for (auto &c : changes) VitaArgStrings.push_back(c);
			VitaArgv.clear();
			for (auto &s : VitaArgStrings) VitaArgv.push_back(&s[0]);
			VitaArgv.push_back(nullptr);
			argc = (int)VitaArgStrings.size();
			argv = VitaArgv.data();
		}
	}
	if (saveVersion) Vita_CommitFile(VITA_SETTINGS_VERSION, "1\n", 2);

	// Let the engine find IWADs and mods in the data folder without -iwad.
	setenv("DOOMWADDIR", VITA_DATA_DIR, 1);
	setenv("HOME", VITA_DATA_DIR, 1);
}
