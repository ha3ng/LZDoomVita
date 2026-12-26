// [Vita] Measurements for the "Log slow frames" option: draw calls and the
// time spent in them, and memory card reads made by the main thread.
// Nothing is measured while the option is off.

#include "gl/system/gl_system.h"
#include "vita/vita_system.h"
#include "vita/vita_guard.h"
#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>

VitaProfCounter VitaProfGLDraw, VitaProfGLBuffer, VitaProfIO;
unsigned long long VitaProfIOBytes = 0;
VitaProfCounter VitaProfView, VitaProfBSP, VitaProfSprites, VitaProfOpaque, VitaProfTransl, VitaProfEnd2D;
int VitaProfTranslItems = 0;
VitaProfCounter VitaProfTransSort, VitaProfDrawWall, VitaProfDrawFlat, VitaProfDrawSprite, VitaProfDrawModel;

static decltype(_ptrc_glDrawArrays) RealDrawArrays;
static decltype(_ptrc_glDrawElements) RealDrawElements;
static decltype(_ptrc_glBufferData) RealBufferData;
static decltype(_ptrc_glBufferSubData) RealBufferSubData;

static void CODEGEN_FUNCPTR ProfDrawArrays(GLenum mode, GLint first, GLsizei count)
{
	if (!VitaProfEnabled) { RealDrawArrays(mode, first, count); return; }
	unsigned long long t = Vita_TimeUS();
	RealDrawArrays(mode, first, count);
	VitaProfGLDraw.us += Vita_TimeUS() - t;
	VitaProfGLDraw.count++;
}

static void CODEGEN_FUNCPTR ProfDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices)
{
	if (!VitaProfEnabled) { RealDrawElements(mode, count, type, indices); return; }
	unsigned long long t = Vita_TimeUS();
	RealDrawElements(mode, count, type, indices);
	VitaProfGLDraw.us += Vita_TimeUS() - t;
	VitaProfGLDraw.count++;
}

static void CODEGEN_FUNCPTR ProfBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage)
{
	if (!VitaProfEnabled) { RealBufferData(target, size, data, usage); return; }
	unsigned long long t = Vita_TimeUS();
	RealBufferData(target, size, data, usage);
	VitaProfGLBuffer.us += Vita_TimeUS() - t;
	VitaProfGLBuffer.count++;
}

static void CODEGEN_FUNCPTR ProfBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data)
{
	if (!VitaProfEnabled) { RealBufferSubData(target, offset, size, data); return; }
	unsigned long long t = Vita_TimeUS();
	RealBufferSubData(target, offset, size, data);
	VitaProfGLBuffer.us += Vita_TimeUS() - t;
	VitaProfGLBuffer.count++;
}

// Called once the GL function pointers are loaded.
void Vita_HookGLProfiling()
{
	if (RealDrawArrays) return;
	RealDrawArrays = _ptrc_glDrawArrays;		_ptrc_glDrawArrays = ProfDrawArrays;
	RealDrawElements = _ptrc_glDrawElements;	_ptrc_glDrawElements = ProfDrawElements;
	RealBufferData = _ptrc_glBufferData;		_ptrc_glBufferData = ProfBufferData;
	RealBufferSubData = _ptrc_glBufferSubData;	_ptrc_glBufferSubData = ProfBufferSubData;
}

// Every read from the memory card (stdio, the WADs, the sound cache) ends in
// sceIoRead; the link wraps it (-Wl,--wrap=sceIoRead). Only the main
// thread's reads are counted: they are the ones the game waits for.
static SceUID MainThread = -1;
void Vita_ProfSetMainThread() { MainThread = sceKernelGetThreadId(); }

extern "C" int __real_sceIoRead(SceUID fd, void *data, SceSize size);
extern "C" int __wrap_sceIoRead(SceUID fd, void *data, SceSize size)
{
	bool profile = VitaProfEnabled && sceKernelGetThreadId() == MainThread;
	unsigned long long t = profile ? Vita_TimeUS() : 0;
	int r = __real_sceIoRead(fd, data, size);
	// A device I/O error is different from EOF or a missing optional file.
	if ((unsigned)r == 0x80010005u) Vita_CardError();
	if (!profile) return r;
	VitaProfIO.us += Vita_TimeUS() - t;
	VitaProfIO.count++;
	if (r > 0) VitaProfIOBytes += r;
	return r;
}
