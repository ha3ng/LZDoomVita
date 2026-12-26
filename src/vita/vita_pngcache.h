#pragma once
// [Vita] Reuse PNG metadata across launches. Only the original bytes through
// the first IDAT header are cached. The engine still parses palettes and offsets
// for this game, and pixel decoding always opens the original resource.
#include <cstdio>
#ifdef __vita__
#include "vita_guard.h"
#include <cerrno>
#endif
#include <cstring>
#include <cstdint>
#include <vector>
#include <unordered_map>
#include <zlib.h>

class VitaPngCache
{
	struct Header { uint32_t magic, length, check; };
	struct Entry { uint32_t crc, size; uint16_t length, palette, skip, reserved; };
	static constexpr unsigned Limit = 8*1024*1024;
	static constexpr unsigned Magic = 0x32474e50;
	std::vector<unsigned char> bytes;
	std::unordered_map<uint64_t, unsigned> offsets;
	static uint64_t Key(uint32_t crc, uint32_t size) { return uint64_t(crc)<<32 | size; }

	// PLTE bytes are unnecessary for header parsing on Vita. Reinsert a
	// zero-filled gap so original chunk offsets stay valid for pixel reads.
	unsigned char scratch[4096];
	static bool Valid(const unsigned char *p, unsigned n, unsigned size, unsigned &pal, unsigned &skip)
	{
		if (n < 41 || n > 4096 || n > size || memcmp(p,"\211PNG\r\n\032\n\0\0\0\rIHDR",16)) return false;
		if (p[24] > 8 || p[25] > 6) return false;
		bool palette = false;
		for (unsigned i = 33; i+8 <= n; )
		{
			unsigned len = uint32_t(p[i])<<24 | uint32_t(p[i+1])<<16 | uint32_t(p[i+2])<<8 | p[i+3];
			const unsigned char *id = p+i+4;
			if (!memcmp(id,"IDAT",4)) return i+8 == n && len <= size-n && (p[25]!=3 || palette);
			if (len > n-i-8 || !memcmp(id,"IEND",4)) return false;
			if (!memcmp(id,"grAb",4) && len!=8) return false;
			if (!memcmp(id,"tRNS",4) && len>256) return false;
			if (!memcmp(id,"PLTE",4)) {
				palette = len>=3 && len<=768 && len%3==0;
				if (palette && p[25]==3) { pal=i+8; skip=len; }
			}
			i += 12+len;
		}
		return false;
	}
	const unsigned char *Expand(const Entry &e, const unsigned char *p)
	{
		if (!e.skip) return p;
		memcpy(scratch,p,e.palette);
		memset(scratch+e.palette,0,e.skip);
		memcpy(scratch+e.palette+e.skip,p+e.palette,e.length-e.palette-e.skip);
		return scratch;
	}
	bool Index()
	{
		for (unsigned i=0; i<bytes.size(); )
		{
			if (bytes.size()-i < sizeof(Entry) || offsets.size()>=32768) return false;
			Entry e;
			memcpy(&e,bytes.data()+i,sizeof e);
			i += sizeof e;
			if (e.length>sizeof scratch || e.palette+e.skip>e.length ||
				unsigned(e.length-e.skip)>bytes.size()-i) return false;
			unsigned pal=0, skip=0;
			if (!Valid(Expand(e,bytes.data()+i),e.length,e.size,pal,skip) ||
				pal!=e.palette || skip!=e.skip) return false;
			offsets[Key(e.crc,e.size)] = i;
			i += e.length-e.skip;
		}
		return true;
	}
public:
	unsigned hits=0, added=0;
	void Load(const char *path)
	{
		FILE *f=fopen(path,"rb");
		if (!f)
		{
#ifdef __vita__
			if (errno != ENOENT) Vita_CardError();
#endif
			return;
		}
		Header h;
		if (fread(&h,sizeof h,1,f)==1 && h.magic==Magic && h.length && h.length<=Limit)
		{
			bytes.resize(h.length);
			if (fread(bytes.data(),1,h.length,f)!=h.length || crc32(0,bytes.data(),h.length)!=h.check || !Index())
			{
				bytes.clear();
				offsets.clear();
			}
		}
#ifdef __vita__
		if (ferror(f)) Vita_CardError();
#endif
		fclose(f);
	}
	const unsigned char *Find(unsigned crc, unsigned size, unsigned &length)
	{
		auto it=offsets.find(Key(crc,size));
		if (it==offsets.end()) return nullptr;
		auto p=bytes.data()+it->second;
		Entry e;
		memcpy(&e,p-sizeof e,sizeof e);
		length=e.length;
		++hits;
		return Expand(e,p);
	}
	void Add(unsigned crc, unsigned size, const unsigned char *p, unsigned length)
	{
		unsigned pal=0, skip=0;
		if (bytes.size()+sizeof(Entry)+length>Limit || offsets.size()>=32768 ||
			!Valid(p,length,size,pal,skip) || offsets.count(Key(crc,size))) return;
		Entry e={crc,size,uint16_t(length),uint16_t(pal),uint16_t(skip),0};
		unsigned i=bytes.size();
		bytes.resize(i+sizeof e+length-skip);
		memcpy(bytes.data()+i,&e,sizeof e);
		i+=sizeof e;
		memcpy(bytes.data()+i,p,pal);
		memcpy(bytes.data()+i+pal,p+pal+skip,length-pal-skip);
		offsets[Key(crc,size)]=i;
		++added;
	}
	bool Save(const char *path, const char *temp)
	{
		if (!added) return true;
#ifdef __vita__
		(void)temp;
		Header h={Magic,unsigned(bytes.size()),uint32_t(crc32(0,bytes.data(),bytes.size()))};
		return Vita_CommitFile(path,&h,sizeof h,bytes.data(),bytes.size());
#else
		FILE *f=fopen(temp,"wb");
		if (!f) return false;
		Header h={Magic,unsigned(bytes.size()),uint32_t(crc32(0,bytes.data(),bytes.size()))};
		bool ok=fwrite(&h,sizeof h,1,f)==1 && fwrite(bytes.data(),1,h.length,f)==h.length;
		if (fclose(f) || !ok) { remove(temp); return false; }
		if (!rename(temp,path)) return true;
		// Some Vita filesystems cannot replace an existing destination.
		if (!remove(path) && !rename(temp,path)) return true;
		remove(temp);
		return false;
#endif
	}
};
