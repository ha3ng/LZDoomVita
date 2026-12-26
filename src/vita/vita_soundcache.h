/*
** vita_soundcache.h
** [Vita] Decoded-sound cache on the memory card, filled in the background.
**
** Decoding an Ogg Vorbis sound takes 30-220 ms on the Vita's 444 MHz CPU,
** and the engine does it on the main thread the first time a sound plays,
** which stalls the game (an exploding barrel in Brutal Doom: ~1 s). This
** cache keeps the decoded PCM of compressed sounds in
** ux0:data/lzdoom/cache/sounds.pak, so later loads are a file read. A worker
** thread on another CPU core decodes sounds that are not cached yet while
** the game runs; the main thread only hands it the compressed data.
**
** The worker never touches the engine or OpenAL: it decodes with the
** function given to VitaSndCache_Init and writes files.
**
** This file is part of the Vita port of LZDoom and is distributed under the
** same license as the rest of the program (GPLv3).
*/

#pragma once
#include <atomic>

#include <stdint.h>
#include <vector>

struct VitaPcm
{
	int channels = 0;			// 1 or 2
	int bits = 0;				// 8 or 16
	int rate = 0;
	uint32_t loopStart = 0;		// in sample frames
	uint32_t loopEnd = 0;		// in sample frames, 0 = no loop end
	std::vector<uint8_t> data;
};

// Decodes compressed sound data to PCM. Must be safe to call from the worker.
typedef bool (*VitaPcmDecoder)(const uint8_t *data, int length, VitaPcm &out);

void VitaSndCache_Init(VitaPcmDecoder decoder);
void VitaSndCache_Shutdown();

// True if this sound is on the card (ready to read).
bool VitaSndCache_Has(uint64_t key);
// Duration from the in-memory PCM header. Does not open the pack.
bool VitaSndCache_LengthMS(uint64_t key, unsigned &ms);
// True if it is on the card, known to be undecodable, or queued.
bool VitaSndCache_Known(uint64_t key);
// Reads a cached sound. False if it is missing or unreadable.
bool VitaSndCache_Read(uint64_t key, VitaPcm &out);
// Starts reading a cached sound on another thread; VitaSndCache_Read then
// returns it without touching the card. ReadState: 0 = still reading,
// 1 = read, 2 = failed (load it the usual way).
void VitaSndCache_RequestRead(uint64_t key);
int VitaSndCache_ReadState(uint64_t key);
// Saves a sound the main thread just decoded (written by the worker).
void VitaSndCache_Store(uint64_t key, VitaPcm &&pcm);
// Decodes and saves a sound in the background.
void VitaSndCache_Prefetch(uint64_t key, std::vector<uint8_t> &&compressed);
// True when the worker is idle and could take another prefetch.
bool VitaSndCache_Idle();

// Building the whole cache at once: BuildBegin starts decoder threads on two
// cores, BuildAdd queues a sound (false if it is cached or queued already;
// waits while the queue is full), BuildEnd waits for all and flushes the card.
void VitaSndCache_BuildBegin();
bool VitaSndCache_BuildAdd(uint64_t key, std::vector<uint8_t> &&compressed);
void VitaSndCache_BuildProgress(int &written, int &failed);
void VitaSndCache_BuildEnd();

// [Vita] Nonblocking launcher scan. PeekStats returns false while pending.
void VitaSndCache_StartScan();
bool VitaSndCache_PeekStats(int &sounds, long long &bytes);
bool VitaSndCache_DeleteAll();

// Whether background prefetching runs at all (vita_soundprefetch cvar).
extern std::atomic<bool> VitaSndPrefetchEnabled;
bool VitaSndCache_CanAppend();

// True for data worth caching: formats that are slow to decode.
bool VitaSndCache_IsCompressed(const uint8_t *data, int length);
