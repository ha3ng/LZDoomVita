/*
** i_specialpaths_vita.cpp
** [Vita] Where LZDoom keeps its files on the PS Vita.
**
** Everything lives under ux0:data/lzdoom/: IWADs and mods next to the
** config, with saves, screenshots and the node cache in subfolders.
** The engine pk3s (lzdoom.pk3, lights.pk3, brightmaps.pk3) ship inside the
** VPK at app0:/ and are found through the progdir search path.
**
** This file is part of the Vita port of LZDoom and is distributed under the
** same license as the rest of the program (GPLv3).
*/

#include <sys/stat.h>
#include <sys/types.h>
#include "i_system.h"
#include "cmdlib.h"
#include "version.h"
#include "vita/vita_system.h"

static FString VitaDir(const char *sub, bool create)
{
	FString path = VITA_DATA_DIR;
	path += sub;
	if (create) CreatePath(path);
	return path;
}

FString GetUserFile (const char *file)
{
	FString path = VitaDir("", true);
	path += file;
	return path;
}

FString M_GetAppDataPath(bool create)
{
	return VitaDir("", create);
}

FString M_GetCachePath(bool create)
{
	return VitaDir("cache/", create);
}

FString M_GetAutoexecPath()
{
	return GetUserFile("autoexec.cfg");
}

FString M_GetCajunPath(const char *botfilename)
{
	FString path = GetUserFile(botfilename);
	if (!FileExists(path))
	{
		path = VITA_APP_DIR;
		path << botfilename;
		if (!FileExists(path))
		{
			path = "";
		}
	}
	return path;
}

FString M_GetConfigPath(bool for_reading)
{
	return GetUserFile(GAMENAMELOWERCASE ".ini");
}

FString M_GetScreenshotsPath()
{
	return VitaDir("screenshots/", true);
}

FString M_GetSavegamesPath()
{
	return VitaDir("saves/", true);
}

FString M_GetDocumentsPath()
{
	return VitaDir("", true);
}
