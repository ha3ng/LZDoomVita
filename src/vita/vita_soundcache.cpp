/*
** vita_soundcache.cpp
** [Vita] Decoded-sound cache on the memory card, filled in the background.
** See vita_soundcache.h.
**
** This file is part of the Vita port of LZDoom and is distributed under the
** same license as the rest of the program (GPLv3).
*/

#include <stdio.h>
#include <string.h>
#include <thread>
#include <system_error>
#include <atomic>
#include <chrono>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <string>

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/cpu.h>

#include "vita_soundcache.h"
#include "vita_system.h"
#include "vita/vita_guard.h"

#ifndef VITA_DATA_DIR
#define VITA_DATA_DIR "ux0:data/lzdoom/"
#endif

// All sounds live in one file that only ever grows at the end. The first
// version kept one file per sound (written as .tmp, then renamed), which
// meant thousands of directory updates on the card in one folder; a game
// closed or a Vita switched off in the middle of that could leave the
// folder damaged. Now a record is written in one place, flushed to the card,
// and only counts once its closing marker is there, so an interrupted write
// is simply ignored (and overwritten) at the next start.
static const char PackFile[] = VITA_DATA_DIR "cache/sounds.pak";
static const uint32_t RecordMagic = 0x32505356;	// "VSP2"
static const uint32_t CommitMagic = 0x454E4F44;	// "DONE"
static const long long MaxPackSize = 768ll << 20;

struct RecordHeader
{
	uint32_t magic;
	uint32_t keyLo, keyHi;
	uint32_t channels;		// 0: the sound could not be decoded (don't retry)
	uint32_t bits;
	uint32_t rate;
	uint32_t loopStart;
	uint32_t loopEnd;
	uint32_t dataSize;
	uint32_t checksum;		// of the data; checked when read
};

struct Entry
{
	RecordHeader h;
	long long dataPos;
};

struct Job
{
	uint64_t key;
	bool decode;					// true: decode `compressed`; false: write `pcm`
	std::vector<uint8_t> compressed;
	VitaPcm pcm;
};

std::atomic<bool> VitaSndPrefetchEnabled{true};
static std::atomic<bool> packReadOnly{false};
bool VitaSndCache_CanAppend()
{
	return VitaSndPrefetchEnabled && !packReadOnly && Vita_CanWrite();
}

static VitaPcmDecoder Decoder;
static std::mutex Lock;
static std::condition_variable Wake;
static std::deque<Job> Jobs;
static std::unordered_map<uint64_t, Entry> OnCard;	// readable sounds
static std::unordered_set<uint64_t> Failed;			// could not be decoded
static std::unordered_set<uint64_t> Queued;			// waiting for the worker
static long long AppendPos;		// where the next record goes
static std::mutex WriteLock;	// guards AppendPos and the pack writes
static bool Busy;
static bool Quit;
static std::thread Worker;
static bool Started;

bool VitaSndCache_IsCompressed(const uint8_t *data, int length)
{
	if (length < 4) return false;
	if (!memcmp(data, "OggS", 4)) return true;						// Vorbis/Opus
	if (!memcmp(data, "fLaC", 4)) return true;						// FLAC
	if (!memcmp(data, "ID3", 3)) return true;						// MP3 with tag
	if (data[0] == 0xFF && (data[1] & 0xE0) == 0xE0) return true;	// MP3 frame
	return false;
}

static uint32_t Checksum(const uint8_t *data, size_t size)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < size; i++) { h ^= data[i]; h *= 16777619u; }
	return h;
}

static bool ReadAll(SceUID fd, void *buf, unsigned size)
{
	return size == 0 || sceIoRead(fd, buf, size) == (int)size;
}

static bool WriteAll(SceUID fd, const void *buf, unsigned size)
{
	return size == 0 || sceIoWrite(fd, buf, size) == (int)size;
}

// The launcher starts this before its first frame. Publish an immutable
// snapshot to the UI, then transfer ownership when OpenAL starts.
struct PackScan
{
	std::unordered_map<uint64_t, Entry> sounds;
	std::unordered_set<uint64_t> failed;
	long long end = 0, valid = 0;
	SceIoStat stamp = {};
	bool reusable = false, missing = false;
	std::thread worker;
	std::atomic<bool> ready{false}, cancel{false};
	void Stop()
	{
		cancel = true;
		if (worker.joinable()) worker.join();
	}
	~PackScan() { Stop(); }
};
static PackScan scan;

static bool SamePack()
{
	SceIoStat st = {};
	return scan.reusable && sceIoGetstat(PackFile, &st)==0 && st.st_size == scan.end &&
		!memcmp(&st.st_mtime, &scan.stamp.st_mtime, sizeof st.st_mtime);
}

static void ScanPack()
{
	scan.sounds.clear();
	scan.failed.clear();
	scan.end = scan.valid = 0;
	scan.reusable = scan.missing = false;
	if (!Vita_CanWrite()) return;
	SceUID fd = sceIoOpen(PackFile, SCE_O_RDONLY, 0);
	if (fd < 0)
	{
		// Only a missing file is a fresh cache. Never overwrite a pack
		// whose directory or header could not be read.
		scan.missing = (unsigned)fd == 0x80010002u; // SCE_ERROR_ERRNO_ENOENT
		if (!scan.missing) Vita_CardError();
		return;
	}
	unsigned generation = Vita_ResumeGeneration();
	long long end = sceIoLseek(fd, 0, SCE_SEEK_END);
	scan.end = end;
	bool ok = sceIoGetstat(PackFile, &scan.stamp)==0 && scan.stamp.st_size==end;
	// A commit marker and the next header are contiguous. Read them together.
	RecordHeader h = {};
	long long pos = 0;
	if (end >= (long long)sizeof h + 4)
		ok = (sceIoLseek(fd, 0, SCE_SEEK_SET)==0 && ReadAll(fd, &h, sizeof h)) && ok;
	while (!scan.cancel && pos + (long long)sizeof h + 4 <= end && h.magic == RecordMagic)
	{
		if (Vita_Paused() || generation != Vita_ResumeGeneration()) { ok = false; break; }
		long long dataPos = pos + sizeof h;
		long long next = dataPos + h.dataSize + 4;
		if (next > end) break;
		struct { uint32_t commit; RecordHeader header; } tail = {};
		bool more = next + (long long)sizeof h + 4 <= end;
		if (sceIoLseek(fd, next-4, SCE_SEEK_SET)!=next-4 || !ReadAll(fd, &tail, more ? sizeof tail : 4))
		{
			ok = false;
			break;
		}
		if (tail.commit != CommitMagic) break;
		uint64_t key = h.keyLo | (uint64_t(h.keyHi) << 32);
		if (h.channels == 0) scan.failed.insert(key);
		else if ((h.channels == 1 || h.channels == 2) && (h.bits == 8 || h.bits == 16) && h.rate > 0)
			scan.sounds[key] = { h, dataPos };
		pos = next;
		h = tail.header;
	}
	if (sceIoClose(fd) < 0) ok = false;
	// A short final record can follow an interrupted append. A complete
	// record with a broken header or commit marker is not a safe append point.
	bool invalid = pos + (long long)sizeof h + 4 <= end &&
		(h.magic != RecordMagic || pos + (long long)sizeof h + h.dataSize + 4 <= end);
	if (!ok && !scan.cancel && !Vita_Paused() && generation == Vita_ResumeGeneration())
		Vita_CardError();
	scan.valid = pos;
	scan.reusable = ok && !invalid && !scan.cancel && generation == Vita_ResumeGeneration();
}

void VitaSndCache_StartScan()
{
	if (Started || scan.worker.joinable()) return;
	scan.ready = false;
	scan.cancel = false;
	try
	{
		scan.worker = std::thread([] {
			sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_2);
			sceKernelChangeThreadPriority(0, sceKernelGetThreadCurrentPriority()+8);
			ScanPack();
			scan.ready = true;
		});
	}
	catch (const std::system_error &)
	{
		scan.ready = true; // the synchronous fallback runs during sound init
	}
}

// Appends one record. With `sync`, it is flushed to the card before this
// returns; the cache builder flushes every few records instead (much faster),
// and the checksum catches data that never made it to the card.
static bool AppendRecord(uint64_t key, const VitaPcm *pcm, Entry &out, bool sync = true)
{
	std::lock_guard<std::mutex> wl(WriteLock);
	if (!VitaSndCache_CanAppend()) return false;
	const long long length = sizeof(RecordHeader) + 4 + (pcm ? pcm->data.size() : 0);
	if (AppendPos > MaxPackSize - length) { packReadOnly = true; return false; }
	SceUID fd = sceIoOpen(PackFile, SCE_O_WRONLY | (AppendPos == 0 ? SCE_O_CREAT : 0), 0666);
	if (fd < 0) { Vita_CardError(); return false; }
	RecordHeader h = {};
	h.magic = RecordMagic;
	h.keyLo = (uint32_t)key;
	h.keyHi = (uint32_t)(key >> 32);
	if (pcm)
	{
		h.channels = pcm->channels;
		h.bits = pcm->bits;
		h.rate = pcm->rate;
		h.loopStart = pcm->loopStart;
		h.loopEnd = pcm->loopEnd;
		h.dataSize = (uint32_t)pcm->data.size();
		h.checksum = Checksum(pcm->data.data(), pcm->data.size());
	}
	// A resumed process must not seek past a truncated or missing pack.
	long long end = sceIoLseek(fd, 0, SCE_SEEK_END);
	bool ok = end >= AppendPos && (!scan.missing || AppendPos != 0 || end == 0) &&
		sceIoLseek(fd, AppendPos, SCE_SEEK_SET) == AppendPos &&
		WriteAll(fd, &h, sizeof h) &&
		(!pcm || WriteAll(fd, pcm->data.data(), (unsigned)pcm->data.size()));
	if (ok) ok = WriteAll(fd, &CommitMagic, 4);
	if (ok && sync) ok = sceIoSyncByFd(fd, 0) >= 0;
	if (sceIoClose(fd) < 0) ok = false;
	if (!ok) { Vita_CardError(); return false; }
	out.h = h;
	out.dataPos = AppendPos + sizeof h;
	AppendPos += sizeof h + h.dataSize + 4;
	return true;
}

static void WorkerMain()
{
	// Keep out of the main thread's way: another core, lower priority.
	sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_2);
	sceKernelChangeThreadPriority(0, sceKernelGetThreadCurrentPriority() + 8);
	for (;;)
	{
		Job job;
		{
			std::unique_lock<std::mutex> lock(Lock);
			Wake.wait(lock, [] { return Quit || !Jobs.empty(); });
			if (Quit) return;
			job = std::move(Jobs.front());
			Jobs.pop_front();
			Busy = true;
		}

		VitaPcm decoded;
		const VitaPcm *pcm = &job.pcm;
		const bool allowed = VitaSndCache_CanAppend();
		if (!allowed) pcm = nullptr;
		else if (job.decode)
		{
			bool good = Decoder && Decoder(job.compressed.data(), (int)job.compressed.size(), decoded);
			job.compressed.clear();
			job.compressed.shrink_to_fit();
			pcm = good ? &decoded : nullptr;	// remembered as failed
		}

		// Don't start a write once the game is quitting.
		bool quitting;
		{
			std::lock_guard<std::mutex> lock(Lock);
			quitting = Quit;
		}
		Entry entry;
		bool ok = allowed && !quitting && AppendRecord(job.key, pcm, entry);

		std::unique_lock<std::mutex> lock(Lock);
		Queued.erase(job.key);
		if (ok)
		{
			if (pcm) OnCard[job.key] = entry;
			else Failed.insert(job.key);
		}
		// Rest between sounds: back-to-back decodes and card writes slowed the
		// game down (the main thread reads lumps and textures from the same card).
		Wake.wait_for(lock, std::chrono::milliseconds(300), [] { return Quit; });
		Busy = false;
		if (Quit) return;
	}
}

void VitaSndCache_Init(VitaPcmDecoder decoder)
{
	if (Started) return;
	Decoder = decoder;
	// Vita_Init already created the cache directory before scanning.
	auto start = Vita_TimeUS();
	if (scan.worker.joinable()) scan.worker.join();
	bool reused = SamePack();
	scan.cancel = false;
	if (!reused) ScanPack();
	// Stay read-only after a failed scan. Never overwrite an unknown tail.
	packReadOnly = !scan.reusable && !scan.missing;
	OnCard = std::move(scan.sounds);
	Failed = std::move(scan.failed);
	AppendPos = scan.valid;
	scan.reusable = false;
	if (packReadOnly) Vita_Log("Sound cache read-only after an incomplete or invalid scan");
	else if (scan.valid < scan.end) Vita_Log("Sound cache: ignoring %lld bytes of an interrupted write", scan.end-scan.valid);
	Vita_Log("Sound index: %s, main thread %.1f ms", reused ? "reused" : "scanned", (Vita_TimeUS()-start)/1000.);
	Vita_Log("Sound cache: %d decoded sounds on the card (%d undecodable)", (int)OnCard.size(), (int)Failed.size());
	Quit = false;
	Worker = std::thread(WorkerMain);
	Started = true;
}

static void StopReader();

void VitaSndCache_Shutdown()
{
	if (!Started) return;
	{
		std::lock_guard<std::mutex> lock(Lock);
		Quit = true;
		Jobs.clear();
	}
	Wake.notify_all();
	// Waits for a write in progress to finish (a decode in progress is dropped).
	Worker.join();
	StopReader();
	Started = false;
}

bool VitaSndCache_Has(uint64_t key)
{
	std::lock_guard<std::mutex> lock(Lock);
	return OnCard.count(key) != 0;
}

bool VitaSndCache_LengthMS(uint64_t key, unsigned &ms)
{
	std::lock_guard<std::mutex> lock(Lock);
	auto it = OnCard.find(key);
	if (it == OnCard.end()) return false;
	const auto &h = it->second.h;
	if ((h.channels != 1 && h.channels != 2) || (h.bits != 8 && h.bits != 16) || !h.rate) return false;
	const unsigned stride = h.channels * (h.bits / 8);
	if (!h.dataSize || h.dataSize % stride) return false;
	const auto duration = (uint64_t(h.dataSize / stride) * 1000) / h.rate;
	if (duration > 0xffffffffu) return false;
	ms = unsigned(duration);
	return true;
}

bool VitaSndCache_Known(uint64_t key)
{
	std::lock_guard<std::mutex> lock(Lock);
	return OnCard.count(key) != 0 || Failed.count(key) != 0 || Queued.count(key) != 0;
}

bool VitaSndCache_Idle()
{
	std::lock_guard<std::mutex> lock(Lock);
	return Started && VitaSndCache_CanAppend() && !Busy && Jobs.empty();
}

// --- Reads ahead of time ---------------------------------------------------
// The first play of a cached sound used to read it on the main thread: 30-60 ms
// for a few hundred KB from the card, in the middle of an explosion. The sound
// engine now asks for it here, holds the sound back, and starts it a frame or
// two later, when this thread has read it.

static std::mutex ReadLock;
static std::condition_variable ReadWake;
static std::deque<uint64_t> ReadQueue;
static std::unordered_map<uint64_t, VitaPcm> ReadDone;
static std::unordered_set<uint64_t> ReadPending, ReadFailed;
static std::thread Reader;
static bool ReaderQuit;

static bool ReadFromCard(uint64_t key, VitaPcm &out);

static void ReaderMain()
{
	sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_1);
	for (;;)
	{
		uint64_t key;
		{
			std::unique_lock<std::mutex> lock(ReadLock);
			ReadWake.wait(lock, [] { return ReaderQuit || !ReadQueue.empty(); });
			if (ReaderQuit) return;
			key = ReadQueue.front();
			ReadQueue.pop_front();
		}
		VitaPcm pcm;
		bool ok = ReadFromCard(key, pcm);
		std::lock_guard<std::mutex> lock(ReadLock);
		ReadPending.erase(key);
		if (ok) ReadDone[key] = std::move(pcm);
		else ReadFailed.insert(key);
	}
}

void VitaSndCache_RequestRead(uint64_t key)
{
	if (!Started) return;
	{
		std::lock_guard<std::mutex> lock(ReadLock);
		if (ReadPending.count(key) || ReadDone.count(key) || ReadFailed.count(key)) return;
		ReadPending.insert(key);
		ReadQueue.push_back(key);
		if (!Reader.joinable())
		{
			ReaderQuit = false;
			Reader = std::thread(ReaderMain);
		}
	}
	ReadWake.notify_one();
}

int VitaSndCache_ReadState(uint64_t key)
{
	std::lock_guard<std::mutex> lock(ReadLock);
	if (ReadPending.count(key)) return 0;
	if (ReadDone.count(key)) return 1;
	ReadFailed.erase(key);	// reported once; the next load decodes it normally
	return 2;
}

static void StopReader()
{
	{
		std::lock_guard<std::mutex> lock(ReadLock);
		ReaderQuit = true;
		ReadQueue.clear();
	}
	ReadWake.notify_all();
	if (Reader.joinable()) Reader.join();
	ReadDone.clear();
	ReadPending.clear();
	ReadFailed.clear();
}

bool VitaSndCache_Read(uint64_t key, VitaPcm &out)
{
	{
		std::lock_guard<std::mutex> lock(ReadLock);
		auto it = ReadDone.find(key);
		if (it != ReadDone.end())
		{
			out = std::move(it->second);	// read ahead: no card access now
			ReadDone.erase(it);
			return true;
		}
	}
	return ReadFromCard(key, out);
}

static bool ReadFromCard(uint64_t key, VitaPcm &out)
{
	if (!Vita_CanWrite()) return false;
	Entry e;
	{
		std::lock_guard<std::mutex> lock(Lock);
		auto it = OnCard.find(key);
		if (it == OnCard.end()) return false;
		e = it->second;
	}
	bool ok = false;
	SceUID fd = sceIoOpen(PackFile, SCE_O_RDONLY, 0);
	if (fd >= 0)
	{
		out.channels = e.h.channels;
		out.bits = e.h.bits;
		out.rate = e.h.rate;
		out.loopStart = e.h.loopStart;
		out.loopEnd = e.h.loopEnd;
		out.data.resize(e.h.dataSize);
		ok = sceIoLseek(fd, e.dataPos, SCE_SEEK_SET) == e.dataPos && ReadAll(fd, out.data.data(), e.h.dataSize);
		if (sceIoClose(fd) < 0) ok = false;
	}
	if (!ok) Vita_CardError();
	if (!ok || Checksum(out.data.data(), out.data.size()) != e.h.checksum)
	{
		packReadOnly = true;
		// Unreadable: decode it normally from now on.
		out.data.clear();
		std::lock_guard<std::mutex> lock(Lock);
		OnCard.erase(key);
		Failed.insert(key);
	}
	return ok;
}

static void Push(Job &&job)
{
	if (!Started || !VitaSndCache_CanAppend()) return;
	{
		std::lock_guard<std::mutex> lock(Lock);
		if (Quit || OnCard.count(job.key) || Failed.count(job.key) || Queued.count(job.key)) return;
		Queued.insert(job.key);
		Jobs.push_back(std::move(job));
	}
	Wake.notify_one();
}

void VitaSndCache_Store(uint64_t key, VitaPcm &&pcm)
{
	Job job;
	job.key = key;
	job.decode = false;
	job.pcm = std::move(pcm);
	Push(std::move(job));
}

void VitaSndCache_Prefetch(uint64_t key, std::vector<uint8_t> &&compressed)
{
	Job job;
	job.key = key;
	job.decode = true;
	job.compressed = std::move(compressed);
	Push(std::move(job));
}

// ---------------------------------------------------------------------------
// Building the whole cache at once (launcher: Settings > Build sound cache)
// ---------------------------------------------------------------------------

static std::deque<Job> BuildJobs;
static std::condition_variable BuildWake, BuildRoom;
static std::vector<std::thread> Builders;
static bool BuildDone;
static int BuildWritten, BuildFailed, BuildSinceSync;

static void BuilderMain(int core)
{
	sceKernelChangeThreadCpuAffinityMask(0, core);
	for (;;)
	{
		Job job;
		{
			std::unique_lock<std::mutex> lock(Lock);
			BuildWake.wait(lock, [] { return BuildDone || !BuildJobs.empty(); });
			if (BuildJobs.empty()) return;
			job = std::move(BuildJobs.front());
			BuildJobs.pop_front();
		}
		BuildRoom.notify_one();

		VitaPcm pcm;
		const bool allowed = VitaSndCache_CanAppend();
		bool good = allowed && Decoder && Decoder(job.compressed.data(), (int)job.compressed.size(), pcm);
		job.compressed.clear();
		job.compressed.shrink_to_fit();
		Entry entry;
		bool ok = allowed && AppendRecord(job.key, good ? &pcm : nullptr, entry, false);

		bool sync = false;
		{
			std::lock_guard<std::mutex> lock(Lock);
			Queued.erase(job.key);
			if (ok)
			{
				if (good) { OnCard[job.key] = entry; BuildWritten++; }
				else { Failed.insert(job.key); BuildFailed++; }
			}
			else ++BuildFailed; // every queued job must reach a terminal state
			if (ok && ++BuildSinceSync >= 32) { BuildSinceSync = 0; sync = true; }
		}
		if (sync) Vita_SyncCard();
	}
}

void VitaSndCache_BuildBegin()
{
	if (!Started) return;
	std::lock_guard<std::mutex> lock(Lock);
	BuildDone = false;
	BuildWritten = BuildFailed = BuildSinceSync = 0;
	// The main thread (core 0) reads the lumps; two cores decode.
	Builders.emplace_back(BuilderMain, SCE_KERNEL_CPU_MASK_USER_1);
	Builders.emplace_back(BuilderMain, SCE_KERNEL_CPU_MASK_USER_2);
}

bool VitaSndCache_BuildAdd(uint64_t key, std::vector<uint8_t> &&compressed)
{
	if (Builders.empty() || !VitaSndCache_CanAppend()) return false;
	{
		std::unique_lock<std::mutex> lock(Lock);
		if (OnCard.count(key) || Failed.count(key) || Queued.count(key)) return false;
		BuildRoom.wait(lock, [] { return BuildJobs.size() < 6; });
		Queued.insert(key);
		Job job;
		job.key = key;
		job.decode = true;
		job.compressed = std::move(compressed);
		BuildJobs.push_back(std::move(job));
	}
	BuildWake.notify_one();
	return true;
}

void VitaSndCache_BuildProgress(int &written, int &failed)
{
	std::lock_guard<std::mutex> lock(Lock);
	written = BuildWritten;
	failed = BuildFailed;
}

void VitaSndCache_BuildEnd()
{
	{
		std::lock_guard<std::mutex> lock(Lock);
		BuildDone = true;
	}
	BuildWake.notify_all();
	for (auto &t : Builders) t.join();
	Builders.clear();
	Vita_SyncCard();
}

bool VitaSndCache_PeekStats(int &sounds, long long &bytes)
{
	if (Started)
	{
		std::lock_guard<std::mutex> lock(Lock);
		sounds = int(OnCard.size());
		std::lock_guard<std::mutex> wl(WriteLock);
		bytes = AppendPos;
		return true;
	}
	if (!scan.ready) return false;
	sounds = int(scan.sounds.size());
	bytes = scan.end;
	return true;
}

bool VitaSndCache_DeleteAll()
{
	if (Started || !Vita_CanWrite()) return false;
	scan.Stop();
	bool ok = sceIoRemove(PackFile) >= 0;
	scan.reusable = false;
	scan.sounds.clear();
	scan.failed.clear();
	scan.valid = scan.end = 0;
	if (!ok) VitaSndCache_StartScan();
	else scan.ready = true;
	return ok;
}
