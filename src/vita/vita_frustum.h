#pragma once

#include <cmath>
#include <algorithm>

// [Vita] Conservative visibility tests for sprites and wall marks.
// GL coordinates are (x,z,y). Rows w +/- x and w +/- y are the side planes.
struct VitaSpriteFrustum
{
	float planes[4][4] = {};
	float normals[4] = {};
	bool enabled = false;

	template<class T> void Set(const T *m)
	{
		for (int i = 0; i < 4; ++i)
			for (int c = 0; c < 4; ++c)
				planes[i][c] = float(m[4*c+3] + (i & 1 ? -m[4*c+i/2] : m[4*c+i/2]));
		for (int i = 0; i < 4; ++i)
		{
			const float *p = planes[i];
			normals[i] = std::sqrt(p[0]*p[0] + p[1]*p[1] + p[2]*p[2]);
		}
		enabled = true;
	}

	// A rectangle rotated around its origin or its own center stays inside
	// this bound. The sum covers the center offset plus the half diagonal.
	bool OutsideSprite(float x, float y, float z, float width, float height,
		float left, float top, float sx, float sy, float dx, float dy) const
	{
		if (!enabled) return false;
		const float ex = (std::fabs(left - width*0.5f) + width*0.5f + 1) * std::fabs(sx) + std::fabs(dx);
		const float ey = (std::fabs(top - height*0.5f) + height*0.5f + 1) * std::fabs(sy) + std::fabs(dy);
		return OutsideSphere(x, y, z, ex + ey + 1);
	}

	bool OutsideSphere(float x, float y, float z, float radius) const
	{
		if (!enabled) return false;
		for (int i = 0; i < 4; ++i)
		{
			const float *p = planes[i];
			if (p[0]*x + p[1]*z + p[2]*y + p[3] + 0.25f < -radius * normals[i]) return true;
		}
		return false;
	}

	bool Outside(float x1, float y1, float x2, float y2, float z1, float z2) const
	{
		if (!enabled) return false;
		for (const auto &p : planes)
		{
			// Use the higher of the two vertical contributions for both edges.
			// Leave a margin for matrix rounding at the screen boundary.
			float a = p[1]*z1, b = p[1]*z2;
			float bias = p[3] + (a > b ? a : b) + 0.25f;
			if (p[0]*x1 + p[2]*y1 + bias < 0 && p[0]*x2 + p[2]*y2 + bias < 0)
				return true;
		}
		return false;
	}
};
extern VitaSpriteFrustum VitaSpriteView;

// A sky or portal pass temporarily replaces the main camera. Restore it
// for subsequent decals, including those drawn in the translucent pass.
struct VitaViewScope
{
	VitaSpriteFrustum saved = VitaSpriteView;
	VitaViewScope() { VitaSpriteView.enabled = false; }
	~VitaViewScope() { VitaSpriteView = saved; }
};

struct VitaCullCounts
{
	unsigned sprites = 0, walls = 0, decals = 0;
};
extern VitaCullCounts VitaCulled;
