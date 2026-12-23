#pragma once
#include <vector>
#include <unordered_map>
#include <unordered_set>

class VMFunction;

// Collected once from typed arguments, before the VM erases their types.
// A plain integer must never be interpreted as a sound or an actor pointer.
struct VitaActionRef
{
	void *actor;
	int sound;
	VMFunction *helper;
};
using VitaActionTable = std::unordered_map<VMFunction *, std::vector<VitaActionRef>>;
VitaActionTable &Vita_ActionTable();
void Vita_ClearActions();

struct VitaMapAssets
{
	struct Frame { int sprite, frame; };
	std::vector<Frame> frames;
	std::vector<int> sounds;
};
extern VitaMapAssets VitaAssets;
