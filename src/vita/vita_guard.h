#pragma once
#include <stddef.h>

// Called from the loading UI, engine and cache workers. The power callback
// only publishes state, never takes engine locks or writes to the card.
void Vita_StartPowerMonitor();
void Vita_SetStartup(bool active);
void Vita_LoadActivity(int delta);
struct VitaLoadScope
{
	VitaLoadScope() { Vita_LoadActivity(1); }
	~VitaLoadScope() { Vita_LoadActivity(-1); }
};
bool Vita_Paused();
unsigned Vita_ResumeGeneration();
bool Vita_CardOK();
void Vita_CardError();
bool Vita_CanWrite();
bool Vita_CommitFile(const char *path, const void *data, size_t size,
	const void *tail = nullptr, size_t tailSize = 0);
void Vita_RecoverSettings(const char *path);
