// [Vita] Reads sprite lumps on another core, so a sprite seen for the first
// time does not stop the game while the memory card seeks to it.
//
// Each random read from the card costs several milliseconds, and a barrel
// explosion brings dozens of new sprites at once. Instead of reading them on
// the spot, the renderer asks Vita_LumpReady(): if the lump is not in memory
// yet, a worker thread reads (and inflates) it and the sprite is left out for
// the one to three frames that takes. The other frames of the same sprite
// (SMK5A0, SMK5B0, ...) are read along with it, since an animation will want
// them next. Finished lumps are put into the lump's cache, where the texture
// code finds them as usual, and let go of after a few seconds.
//
// Only lumps stored plainly or deflated in a WAD or zip on the card are read
// this way; anything else is reported ready and read on the spot as before.

#include <deque>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <unordered_map>
#include <vector>
#include <string>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>
#include <zlib.h>

#include "w_wad.h"
#include "c_cvars.h"
#include "resourcefiles/resourcefile.h"
#include "resourcefiles/file_zip.h"
#include "w_zip.h"
#include "m_swap.h"
#include "vita/vita_system.h"

CVAR(Bool, vita_asyncsprites, true, CVAR_ARCHIVE|CVAR_GLOBALCONFIG)

namespace
{

enum : int { METHOD_STORED_ = 0, METHOD_DEFLATE_ = 8 };

struct Job
{
	int lump;
	std::string path;
	int pos;			// local file header (zip, needHeader) or the data itself
	bool needHeader;	// zip: pos points to the local file header
	int method;
	int packedSize;
	int size;
};

struct Result
{
	int lump;
	char *data;		// new[]'d, size bytes; null if the read failed
	int dataPos;	// where the data starts in the file (zip)
};

enum State : uint8_t { Pending = 1, Failed = 2, InCache = 3 };

struct HeldLump { int lump; unsigned long long since; int size; };

std::mutex Lock;
std::condition_variable Wake;
std::deque<Job> Jobs;
std::vector<Result> Done;
std::thread Worker;
bool Quit = false;

// Main thread only.
std::unordered_map<int, State> States;
std::unordered_map<int, unsigned long long> PendingSince;
std::deque<HeldLump> HeldList;
long long HeldBytes = 0;
int UploadBudget = 0;
bool IndexBuilt = false;
std::unordered_map<uint64_t, std::vector<int>> SpriteSets;	// owner + first 4 chars -> lumps

const long long HeldMax = 12 * 1024 * 1024;		// data waiting to become textures
const unsigned long long HoldUS = 5000000;		// let go of a lump 5 s after it arrived
const unsigned long long GiveUpUS = 3000000;	// a read this late is done on the spot instead
const int UploadsPerFrame = 6;					// new sprite textures created per frame
const int SiblingMax = 48;

// Worker thread only.
std::unordered_map<std::string, SceUID> Files;

SceUID OpenFile(const std::string &path)
{
	auto it = Files.find(path);
	if (it != Files.end()) return it->second;
	SceUID fd = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
	Files[path] = fd;	// a failure is remembered too
	return fd;
}

bool ReadAt(SceUID fd, int pos, void *buf, int len)
{
	if (sceIoLseek(fd, pos, SCE_SEEK_SET) != pos) return false;
	char *p = (char *)buf;
	while (len > 0)
	{
		int got = sceIoRead(fd, p, len);
		if (got <= 0) return false;
		p += got;
		len -= got;
	}
	return true;
}

char *Load(const Job &job, int &dataPos)
{
	SceUID fd = OpenFile(job.path);
	if (fd < 0) return nullptr;
	dataPos = job.pos;
	if (job.needHeader)
	{
		FZipLocalFileHeader lh;
		if (!ReadAt(fd, job.pos, &lh, sizeof lh)) return nullptr;
		if (lh.Magic != ZIP_LOCALFILE) return nullptr;
		dataPos = job.pos + sizeof lh + LittleShort(lh.NameLength) + LittleShort(lh.ExtraLength);
	}
	char *out = new char[job.size];
	if (job.method == METHOD_STORED_)
	{
		if (ReadAt(fd, dataPos, out, job.size)) return out;
	}
	else
	{
		std::vector<char> packed(job.packedSize);
		if (ReadAt(fd, dataPos, packed.data(), job.packedSize))
		{
			z_stream zs = {};
			if (inflateInit2(&zs, -MAX_WBITS) == Z_OK)
			{
				zs.next_in = (Bytef *)packed.data();
				zs.avail_in = job.packedSize;
				zs.next_out = (Bytef *)out;
				zs.avail_out = job.size;
				int err = inflate(&zs, Z_FINISH);
				inflateEnd(&zs);
				if ((err == Z_STREAM_END || err == Z_OK) && zs.avail_out == 0) return out;
			}
		}
	}
	delete[] out;
	return nullptr;
}

void WorkerMain()
{
	// The main thread runs on the first core; the sound cache uses the third.
	sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_1);
	for (;;)
	{
		Job job;
		{
			std::unique_lock<std::mutex> lock(Lock);
			Wake.wait(lock, [] { return Quit || !Jobs.empty(); });
			if (Quit) break;
			job = std::move(Jobs.front());
			Jobs.pop_front();
		}
		int dataPos = 0;
		char *data = Load(job, dataPos);
		std::lock_guard<std::mutex> lock(Lock);
		Done.push_back({ job.lump, data, dataPos });
	}
	for (auto &f : Files) if (f.second >= 0) sceIoClose(f.second);
	Files.clear();
}

// Describes how to read a lump, or returns false if it cannot be read here.
bool MakeJob(int lump, Job &job)
{
	FResourceLump *rl = Wads.GetLumpRecord(lump);
	if (rl == nullptr || rl->Owner == nullptr || rl->LumpSize <= 0) return false;
	job.lump = lump;
	job.path = rl->Owner->FileName.GetChars();
	job.size = rl->LumpSize;
	if (auto zl = rl->VitaAsZip())
	{
		if (zl->Method != METHOD_STORED_ && zl->Method != METHOD_DEFLATE_) return false;
		if (zl->GPFlags & 1) return false;	// encrypted
		job.method = zl->Method;
		job.packedSize = zl->CompressedSize;
		job.pos = zl->Position;
		job.needHeader = (zl->Flags & LUMPFZIP_NEEDFILESTART) != 0;
		return true;
	}
	if (rl->Flags & LUMPF_COMPRESSED) return false;
	int ofs = rl->GetFileOffset();	// plain WAD lumps: known without reading
	if (ofs < 0) return false;
	job.method = METHOD_STORED_;
	job.packedSize = job.size;
	job.pos = ofs;
	job.needHeader = false;
	return true;
}

uint64_t SetKey(FResourceLump *rl)
{
	return (uint64_t)(uintptr_t)rl->Owner << 32 ^ rl->dwName;
}

void BuildIndex()
{
	IndexBuilt = true;
	int n = Wads.GetNumLumps();
	for (int i = 0; i < n; i++)
	{
		if (Wads.GetLumpNamespace(i) != ns_sprites) continue;
		FResourceLump *rl = Wads.GetLumpRecord(i);
		if (rl && rl->Owner) SpriteSets[SetKey(rl)].push_back(i);
	}
}

// Returns false if the lump cannot be read in the background.
bool Request(int lump)
{
	auto st = States.find(lump);
	if (st != States.end()) return st->second != Failed;
	Job job;
	if (!MakeJob(lump, job))
	{
		States[lump] = Failed;
		return false;
	}
	States[lump] = Pending;
	PendingSince[lump] = Vita_TimeUS();
	{
		std::lock_guard<std::mutex> lock(Lock);
		Jobs.push_back(std::move(job));
	}
	Wake.notify_one();
	return true;
}

void Release(const HeldLump &h)
{
	FResourceLump *rl = Wads.GetLumpRecord(h.lump);
	if (rl) rl->ReleaseCache();
	HeldBytes -= h.size;
	States.erase(h.lump);
}

}	// namespace

void Vita_LumpPrefetchInit()
{
	if (Worker.joinable()) return;
	Quit = false;
	Worker = std::thread(WorkerMain);
}

void Vita_LumpPrefetchShutdown()
{
	if (!Worker.joinable()) return;
	{
		std::lock_guard<std::mutex> lock(Lock);
		Quit = true;
		Jobs.clear();
	}
	Wake.notify_one();
	Worker.join();
	for (auto &r : Done) delete[] r.data;
	Done.clear();
}

// Main thread, once per frame: hands finished reads to the lumps and lets
// go of the ones held long enough.
void Vita_LumpPrefetchTick()
{
	UploadBudget = UploadsPerFrame;
	if (!Worker.joinable()) return;
	std::vector<Result> done;
	{
		std::lock_guard<std::mutex> lock(Lock);
		done.swap(Done);
	}
	unsigned long long now = Vita_TimeUS();
	for (auto &r : done)
	{
		PendingSince.erase(r.lump);
		FResourceLump *rl = Wads.GetLumpRecord(r.lump);
		if (r.data == nullptr || rl == nullptr)
		{
			delete[] r.data;
			States[r.lump] = Failed;	// read on the spot from now on
			continue;
		}
		if (rl->Cache != nullptr)
		{
			delete[] r.data;			// read on the spot in the meantime
			States.erase(r.lump);
			continue;
		}
		if (auto zl = rl->VitaAsZip())
		{
			zl->Position = r.dataPos;	// what SetLumpAddress would have found
			zl->Flags &= ~LUMPFZIP_NEEDFILESTART;
		}
		rl->Cache = r.data;
		rl->RefCount = 1;				// ours; ReleaseCache frees it
		States[r.lump] = InCache;
		HeldList.push_back({ r.lump, now, rl->LumpSize });
		HeldBytes += rl->LumpSize;
	}
	while (!HeldList.empty() && (now - HeldList.front().since > HoldUS || HeldBytes > HeldMax))
	{
		Release(HeldList.front());
		HeldList.pop_front();
	}
	// A read that never comes back must not hide a sprite for good.
	for (auto it = PendingSince.begin(); it != PendingSince.end(); )
	{
		if (now - it->second > GiveUpUS)
		{
			States[it->first] = Failed;
			it = PendingSince.erase(it);
		}
		else ++it;
	}
}

// Main thread: is the lump's data in memory, so a texture can be made from
// it without touching the card? If not, starts reading it (and the rest of
// its sprite) and returns false.
bool Vita_LumpReady(int lump, bool isNewTexture)
{
	if (!vita_asyncsprites || !Worker.joinable() || lump < 0 || lump >= Wads.GetNumLumps()) return true;
	FResourceLump *rl = Wads.GetLumpRecord(lump);
	if (rl == nullptr) return true;
	if (rl->Cache != nullptr)
	{
		if (!isNewTexture) return true;
		if (UploadBudget > 0) { UploadBudget--; return true; }
		return false;	// enough new textures this frame
	}
	if (!Request(lump)) return true;	// cannot be read here: read it on the spot

	// The rest of this sprite's frames will be wanted soon.
	if (Wads.GetLumpNamespace(lump) == ns_sprites && HeldBytes < HeldMax / 2)
	{
		if (!IndexBuilt) BuildIndex();
		auto it = SpriteSets.find(SetKey(rl));
		if (it != SpriteSets.end())
		{
			int n = 0;
			for (int other : it->second)
			{
				if (other == lump) continue;
				FResourceLump *orl = Wads.GetLumpRecord(other);
				if (orl->Cache != nullptr) continue;
				Request(other);
				if (++n >= SiblingMax) break;
			}
		}
	}
	return false;
}
