#pragma once
// [Vita] VM and action timers feed console stats only. The hitch logger
// uses its own per-thinker timers.
inline bool MeasureScriptStats()
{
#ifdef __vita__
	extern int VitaActiveStats;
	return VitaActiveStats != 0;
#else
	return true;
#endif
}
