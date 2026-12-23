#pragma once
#include <algorithm>

// Schedule against an absolute 60 Hz clock, including work after the swap.
// Keep sub-ms timer jitter out of the next deadline. A missed frame starts
// a new period immediately, with no wait for another refresh or catch-up burst.
struct VitaFrameClock
{
	using Time = unsigned long long;
	Time due = 0;
	unsigned remainder = 0;
	Time Delay(Time now) const { return now < due ? due - now : 0; }
	void Start(Time now)
	{
		if (!due || now > due + 500 || now < due) due = now;
		remainder += 1000000;
		due += remainder / 60;
		remainder %= 60;
	}
};

// [Vita] A fixed sample count keeps memory and log I/O bounded.
struct VitaFrameWindow
{
	static constexpr unsigned Size = 300;
	unsigned long long frames[Size], total = 0, tics = 0, draw = 0, wait = 0, swap = 0;
	unsigned count = 0, over = 0, over33 = 0, idle = 0, multi = 0;
	unsigned long long sleep = 0, worst = 0, idleUS = 0;
	bool armed = false;
	unsigned rowHits = 0;
	unsigned translucent = 0, spawned = 0, textures = 0, sounds = 0;
	struct SlowFrame
	{
		unsigned long long logic, render, gpu, trim, texture, sound;
		int ticks, spawn;
	} slow = {};

	void Reset()
	{
		total = tics = draw = wait = swap = count = over = over33 = idle = multi = 0;
		sleep = worst = idleUS = rowHits = 0;
		slow = {};
		translucent = spawned = textures = sounds = 0;
		armed = false;
	}

	bool Add(unsigned long long frame, unsigned long long tickUS, unsigned long long drawUS,
		unsigned long long waitUS, unsigned long long swapUS, unsigned long long sleepUS = 0, int ticks = 1,
		int spawn = 0, unsigned long long trim = 0, unsigned long long texture = 0, unsigned long long sound = 0, unsigned hits = 0,
		unsigned translucentItems = 0, unsigned textureCount = 0, unsigned soundCount = 0)
	{
		// Ignore the interval spanning menu exit, initial loading or enabling logging.
		if (!armed || !frame) { armed = true; return false; }
		frames[count++] = frame;
		sleep += sleepUS;
		rowHits += hits;
		translucent += translucentItems;
		spawned += spawn;
		textures += textureCount;
		sounds += soundCount;
		if (frame > worst)
		{
			worst = frame;
			slow = { tickUS, drawUS > swapUS ? drawUS - swapUS : 0, waitUS, trim, texture, sound, ticks, spawn };
		}
		if (frame > 33333) over33++;
		if (ticks == 0) { idle++; idleUS += frame; }
		if (ticks > 1) multi++;
		total += frame;
		tics += tickUS;
		draw += drawUS > swapUS ? drawUS - swapUS : 0;
		wait += waitUS;
		swap += swapUS;
		if (frame > 16667) ++over;
		return count == Size;
	}

	unsigned long long P95()
	{
		const unsigned index = Size * 95 / 100 - 1;
		std::nth_element(frames, frames + index, frames + Size);
		return frames[index];
	}
};
