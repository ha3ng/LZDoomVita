/*
** vita_launcher.h
** [Vita] Start-up launcher: pick an IWAD and mods, then press RUN.
**
** This file is part of the Vita port of LZDoom and is distributed under the
** same license as the rest of the program (GPLv3).
*/

#pragma once

#include <string>
#include <vector>

// Shows the launcher and appends the engine arguments for the chosen IWAD
// and mods (-iwad, -file, -deh) to args. Returns false if the player quit.
// lastError, if not empty, is shown as the previous run's fatal error;
// message as a plain notice (e.g. the result of building the sound cache).
bool Vita_RunLauncher(std::vector<std::string> &args, const std::string &lastError, const std::string &message);

// Loading screen after RUN: fed with the engine's console lines to follow
// its start-up stages, and closed once the engine has drawn its first frame.
void Vita_LoadingNotify(const char *text);
void Vita_LoadingDone();
// Replaces the start-up stages on the loading bar (building the sound cache).
void Vita_LoadingSetProgress(float fraction, const char *label);
