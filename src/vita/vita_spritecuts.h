#pragma once
#include <algorithm>

// Normalized triangular cuts in texture order TL, TR, BL, BR. Each cut
// stops before the nearest nonzero-alpha texel, including a filter margin.
struct VitaSpriteCuts
{
	float d[4];
	bool Measure(const unsigned char *rgba, int stride, int w, int h)
	{
		if (!rgba || w < 16 || h < 16 || w > 1024 || h > 1024) return false;
		const int area = w*h;
		int limit[4] = {area/2, area/2, area/2, area/2};
		for (int y = 0; y < h; ++y)
		{
			const auto *row = rgba + y*stride + 3;
			const int side = y < h/2 ? 0 : 2;
			const int dy = std::min(y,h-1-y)*w;
			for (int k = 0; k < 2; ++k)
			{
				int &bound = limit[side+k];
				for (int x = 0, dist = dy; dist < bound; ++x, dist += h)
				{
					if (row[4*(k ? w-1-x : x)]) { bound = dist; break; }
				}
			}
		}
		float sum = 0;
		for (int i = 0; i < 4; ++i)
		{
			d[i] = float(std::max(0, limit[i]-w-h)) / area;
			sum += d[i]*d[i];
		}
		// Extra vertices only pay off when enough of the quad is empty.
		return sum >= .12f;
	}

	template<class Emit> void Strip(bool mirror, bool flip, Emit emit) const
	{
		const int mask = int(mirror) + 2*int(flip);
		float a = d[mask], b = d[mask^1], c = d[mask^2], e = d[mask^3];
		emit(a, 0); emit(1-b, 0); emit(0, a); emit(1, b);
		emit(0, 1-c); emit(1, 1-e); emit(c, 1); emit(1-e, 1);
	}
};
class FMaterial;
const VitaSpriteCuts *Vita_GetCuts(const FMaterial *material);
