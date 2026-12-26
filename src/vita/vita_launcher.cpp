/*
** vita_launcher.cpp
** [Vita] Start-up launcher: pick an IWAD and mods, then press RUN.
**
** The launcher runs before the engine (and before SDL/vitaGL) and draws with
** the CPU straight into a display framebuffer, so it never touches GXM and
** cannot get in the way of vitaGL initializing it later.
**
** Layout (960x544): IWAD list on the left, mod list on the right, hints and
** the RUN button along the bottom. Works with touch and with the buttons.
**
** This file is part of the Vita port of LZDoom and is distributed under the
** same license as the rest of the program (GPLv3).
*/

#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <string>
#include <vector>
#include <algorithm>
#include <array>
#include <map>
#include <thread>
#include <system_error>
#include <atomic>
#include <mutex>

#include <psp2/display.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/processmgr.h>

#include "vita_system.h"
#include "vita/vita_guard.h"
#include "vita_launcher.h"
#include "vita_soundcache.h"

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------

struct LauncherFile
{
	std::string name;	// shown in the list
	std::string path;	// full path passed to the engine
	long long size = 0;
	bool deh = false;	// DeHackEd patch: loaded with -deh instead of -file
};

static bool HasExt(const std::string &name, const char *const *exts)
{
	size_t dot = name.rfind('.');
	if (dot == std::string::npos) return false;
	std::string ext = name.substr(dot + 1);
	for (auto &c : ext) c = (char)tolower((unsigned char)c);
	for (; *exts; exts++) if (ext == *exts) return true;
	return false;
}

static const char *const IwadOnlyExts[] = { "iwad", "ipk3", "ipk7", nullptr };
static const char *const WadExts[] = { "wad", nullptr };
static const char *const ModExts[] = { "wad", "pk3", "pk7", "pke", "zip", "7z", "deh", "bex", nullptr };
static const char *const DehExts[] = { "deh", "bex", nullptr };

// IWADs are told apart from PWADs by the "IWAD" tag in the WAD header.
static bool IsIwadFile(const std::string &path)
{
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return false;
	char magic[4] = {};
	size_t n = fread(magic, 1, 4, f);
	fclose(f);
	return n == 4 && memcmp(magic, "IWAD", 4) == 0;
}

static bool NameLess(const LauncherFile &a, const LauncherFile &b)
{
	return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
}

static void ScanDir(const std::string &dir, bool modsOnly, std::vector<LauncherFile> &iwads, std::vector<LauncherFile> &mods)
{
	DIR *d = opendir(dir.c_str());
	if (!d) return;
	while (dirent *ent = readdir(d))
	{
		std::string name = ent->d_name;
		// Skip hidden files, including the "._" files macOS leaves behind.
		if (name.empty() || name[0] == '.') continue;

		std::string path = dir + name;
		struct stat st;
		if (stat(path.c_str(), &st) != 0 || S_ISDIR(st.st_mode)) continue;

		LauncherFile file;
		file.name = name;
		file.path = path;
		file.size = st.st_size;
		file.deh = HasExt(name, DehExts);

		if (!modsOnly && (HasExt(name, IwadOnlyExts) || (HasExt(name, WadExts) && IsIwadFile(path))))
			iwads.push_back(file);
		else if (HasExt(name, ModExts))
			mods.push_back(file);
	}
	closedir(d);
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

static const int SCR_W = 960;
static const int SCR_H = 544;

static inline uint32_t RGB(int r, int g, int b) { return 0xFF000000u | (b << 16) | (g << 8) | r; }

static const uint32_t COL_BG        = RGB(16, 18, 24);
static const uint32_t COL_PANEL     = RGB(28, 32, 42);
static const uint32_t COL_PANEL_ACT = RGB(34, 40, 56);
static const uint32_t COL_BORDER    = RGB(60, 68, 88);
static const uint32_t COL_BORDER_ACT= RGB(200, 60, 40);
static const uint32_t COL_CURSOR    = RGB(56, 74, 110);
static const uint32_t COL_TEXT      = RGB(220, 224, 232);
static const uint32_t COL_DIM       = RGB(130, 138, 156);
static const uint32_t COL_TITLE     = RGB(220, 60, 40);
static const uint32_t COL_CHOSEN    = RGB(255, 210, 80);
static const uint32_t COL_RUN       = RGB(40, 150, 80);
static const uint32_t COL_RUN_EDGE  = RGB(90, 210, 130);
static const uint32_t COL_RUN_OFF   = RGB(60, 64, 72);

static uint32_t *fb;			// buffer being drawn
static void FillRect(int x, int y, int w, int h, uint32_t c)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > SCR_W) w = SCR_W - x;
	if (y + h > SCR_H) h = SCR_H - y;
	for (int j = 0; j < h; j++)
	{
		uint32_t *row = fb + (y + j) * SCR_W + x;
		for (int i = 0; i < w; i++) row[i] = c;
	}
}

static void FrameRect(int x, int y, int w, int h, int t, uint32_t c)
{
	FillRect(x, y, w, t, c);
	FillRect(x, y + h - t, w, t, c);
	FillRect(x, y, t, h, c);
	FillRect(x + w - t, y, t, h, c);
}

// Pretendard coverage masks at the four UI sizes. Read only the Hangul
// syllables used by installed games and mods, before drawing the first frame.
static unsigned char font[95*(16*16 + 24*24 + 32*32 + 40*40 + 4)];
static std::map<unsigned, std::array<unsigned char, 288>> hangul;
static bool haveFont;

static unsigned NextChar(const std::string &s, size_t &i)
{
	unsigned char c = s[i++];
	if (c < 128) return c >= 32 && c < 127 ? c : '?';
	int count = c < 192 ? 0 : c < 224 ? 1 : c < 240 ? 2 : 3;
	unsigned u = c & (127 >> (count+1));
	while (count-- && i < s.size() && (s[i]&192)==128) u = (u<<6) | (s[i++]&63);
	return u >= 0xac00 && u <= 0xd7a3 ? u : '?';
}

static int CharW(float scale) { return int(8*scale); }

static const unsigned char *Glyph(unsigned ch, int cell)
{
	int offset = 0;
	for (int n=16; n<cell; n+=8) offset += 95*(1+n*n);
	return font + offset + (ch-32)*(1+cell*cell);
}

static int Advance(unsigned ch, int cell)
{
	if (ch>=128) return cell*5/6;
	return haveFont ? Glyph(ch,cell)[0] : cell/2;
}

static int TextWidth(const std::string &s, float scale)
{
	int width = 0;
	for (size_t i=0; i<s.size();) width += Advance(NextChar(s,i),int(16*scale));
	return width;
}

static void DrawText(int x, int y, const std::string &s, float scale, uint32_t c)
{
	int cell = int(16*scale);
	for (size_t k=0; k<s.size();)
	{
		unsigned ch = NextChar(s,k);
		int step = Advance(ch,cell);
		auto ko = ch>=128 ? hangul.find(ch) : hangul.end();
		const unsigned char *g = ko!=hangul.end() ? ko->second.data() : Glyph(ch<128 ? ch : '?',cell)+1;
		if (!haveFont)
		{
			if (ch!=' ') FrameRect(x+1,y+2,step-2,cell-4,1,c);
			x += step;
			continue;
		}
		for (int j=0;j<cell;++j)
		{
			if (unsigned(y+j)>=SCR_H) continue;
			for (int i=0;i<cell;++i)
			{
				unsigned a;
				if (ko==hangul.end()) a=g[j*cell+i];
				else
				{
					int n = (j*24/cell)*24+i*24/cell;
					a = ((g[n/2] >> ((n&1)?0:4))&15)*17;
				}
				if (!a || unsigned(x+i)>=SCR_W) continue;
				uint32_t &d = fb[(y+j)*SCR_W+x+i];
				if (a==255) { d=c; continue; }
				uint32_t rb = (((c&0xff00ff)*a+(d&0xff00ff)*(256-a))>>8)&0xff00ff;
				uint32_t green = (((c&0xff00)*a+(d&0xff00)*(256-a))>>8)&0xff00;
				d = 0xff000000u | rb | green;
			}
		}
		x += step;
	}
}

static std::string FitPixels(const std::string &s, int width, float scale, bool endOnly=false)
{
	if (TextWidth(s,scale)<=width) return s;
	const int cell = int(16*scale);
	int left = width-TextWidth("...",scale);
	size_t tail=s.size(), head=0;
	while (tail)
	{
		size_t pos=tail-1;
		while (pos && (s[pos]&192)==128) --pos;
		size_t p=pos;
		int w=Advance(NextChar(s,p),cell);
		if (w>left || (!endOnly && left-w<width/2)) break;
		tail=pos;
		left-=w;
	}
	while (!endOnly && head<tail)
	{
		size_t p=head;
		left-=Advance(NextChar(s,p),cell);
		if (left<0) break;
		head=p;
	}
	return s.substr(0,head)+"..."+s.substr(tail);
}

static std::string SizeText(long long bytes)
{
	char buf[32];
	if (bytes >= 1024 * 1024) snprintf(buf, sizeof buf, "%.1fM", bytes / (1024.0 * 1024.0));
	else snprintf(buf, sizeof buf, "%lldK", (bytes + 1023) / 1024);
	return buf;
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

static const float ROW_SCALE = 1.5f;		// 12x24 list text
static const int LIST_Y = 108;				// first row
static const int ROW_H = 40;
static const int VISIBLE_ROWS = 8;			// rows that fit in a panel
static const int PANEL_Y = 64, PANEL_H = LIST_Y - PANEL_Y + VISIBLE_ROWS * ROW_H + 12;
static const int PANEL_W = 456;
static const int PANEL_X[2] = { 16, 488 };
static const int RUN_X = 744, RUN_Y = 466, RUN_W = 200, RUN_H = 64;
static const int ARGS_X = 16, ARGS_Y = 486, ARGS_W = 712, ARGS_H = 44;
static const int SET_X = 800, SET_Y = 8, SET_W = 144, SET_H = 48;	// SETTINGS button

// Settings screen rows
enum { SET_BUILD, SET_DELETE, SET_BACK, SET_QUIT, SET_COUNT };
enum { F_GAME, F_MODS, F_CLEAR, F_SETTINGS, F_ARGS, F_RUN };
static const int CLEAR_X = 824, CLEAR_Y = PANEL_Y+2, CLEAR_W = 112, CLEAR_H = 40;
static const int SROW_X = 16, SROW_Y = 150, SROW_W = 928, SROW_H = 78, SROW_GAP = 12;
static const size_t MAX_ARGS_LEN = 240;

// ---------------------------------------------------------------------------
// On-screen keyboard for the extra command-line arguments. The launcher does
// not use GXM, so the system IME dialog is not available.
// ---------------------------------------------------------------------------

enum { KEY_CHAR, KEY_TEXT, KEY_DEL, KEY_CLEAR, KEY_DONE };
struct OskKey
{
	const char *label;
	const char *text;	// inserted (KEY_CHAR/KEY_TEXT)
	int type;
	int row, col, w;	// grid position and width in columns
};

static const int OSK_COLS = 12;
static const int OSK_X = 16, OSK_Y = 140, OSK_KEY_W = 77, OSK_KEY_H = 52, OSK_GAP = 4;

static std::vector<OskKey> BuildKeys()
{
	std::vector<OskKey> keys;
	static const char *const rows[4] = { "1234567890-+", "qwertyuiop_=", "asdfghjkl:/\"", "zxcvbnm.," };
	static char chars[4][13][2];
	for (int r = 0; r < 4; r++)
	{
		int n = (int)strlen(rows[r]);
		for (int c = 0; c < n; c++)
		{
			chars[r][c][0] = rows[r][c];
			chars[r][c][1] = 0;
			keys.push_back({ chars[r][c], chars[r][c], KEY_CHAR, r, c, 1 });
		}
	}
	keys.push_back({ "SPACE", " ", KEY_CHAR, 3, 9, 3 });
	// Common arguments, inserted as a word.
	keys.push_back({ "-warp",       "-warp ",       KEY_TEXT, 4, 0, 2 });
	keys.push_back({ "-skill",      "-skill ",      KEY_TEXT, 4, 2, 2 });
	keys.push_back({ "-fast",       "-fast",        KEY_TEXT, 4, 4, 2 });
	keys.push_back({ "-nomonsters", "-nomonsters",  KEY_TEXT, 4, 6, 2 });
	keys.push_back({ "-respawn",    "-respawn",     KEY_TEXT, 4, 8, 2 });
	keys.push_back({ "+map",        "+map ",        KEY_TEXT, 4, 10, 2 });
	keys.push_back({ "CLEAR",       nullptr,        KEY_CLEAR, 5, 0, 4 });
	keys.push_back({ "DELETE",      nullptr,        KEY_DEL,   5, 4, 4 });
	keys.push_back({ "DONE",        nullptr,        KEY_DONE,  5, 8, 4 });
	return keys;
}

static void KeyRect(const OskKey &k, int &x, int &y, int &w, int &h)
{
	x = OSK_X + k.col * OSK_KEY_W;
	y = OSK_Y + k.row * (OSK_KEY_H + OSK_GAP);
	w = k.w * OSK_KEY_W - OSK_GAP;
	h = OSK_KEY_H;
}

// Splits the argument line at spaces; "double quotes" keep spaces in one argument.
static std::vector<std::string> SplitArgs(const std::string &line)
{
	std::vector<std::string> out;
	std::string cur;
	bool quoted = false, have = false;
	for (char c : line)
	{
		if (c == '"') { quoted = !quoted; have = true; continue; }
		if (!quoted && (c == ' ' || c == '\t'))
		{
			if (have) out.push_back(cur);
			cur.clear();
			have = false;
			continue;
		}
		cur += c;
		have = true;
	}
	if (have) out.push_back(cur);
	return out;
}

struct ListState
{
	int cursor = 0;
	int scroll = 0;
};

struct Launcher
{
	std::vector<LauncherFile> iwads, mods;
	int chosenIwad = -1;
	std::vector<int> chosenMods;	// indices into mods, in load order
	ListState list[2];				// 0 = IWADs, 1 = mods
	int focus = 0;
	std::string lastError;
	std::string extraArgs;	// typed by the user, added after the launcher's own
	bool editing = false;	// on-screen keyboard shown
	bool settings = false;	// settings screen shown
	int setCursor = 0;
	bool deleteArmed = false;	// "press again to delete"
	bool cacheKnown = false;
	int cacheSounds = 0;
	long long cacheBytes = 0;
	bool build = false;		// run the engine only to build the sound cache
	std::string message;	// notice from the previous run

	void OpenSettings()
	{
		settings = true;
		setCursor = 0;
		deleteArmed = false;
		cacheKnown = VitaSndCache_PeekStats(cacheSounds, cacheBytes);
	}
	std::vector<OskKey> keys = BuildKeys();
	int keyCursor = 0;

	void Insert(const char *text)
	{
		std::string t = text;
		// Words go in as separate arguments.
		if (t.size() > 1 && !extraArgs.empty() && extraArgs.back() != ' ') t = " " + t;
		if (extraArgs.size() + t.size() <= MAX_ARGS_LEN) extraArgs += t;
	}

	void PressKey(int i)
	{
		const OskKey &k = keys[i];
		switch (k.type)
		{
		case KEY_CHAR: case KEY_TEXT: Insert(k.text); break;
		case KEY_DEL: if (!extraArgs.empty()) extraArgs.pop_back(); break;
		case KEY_CLEAR: extraArgs.clear(); break;
		case KEY_DONE: editing = false; break;
		}
	}

	// Moves the key cursor; up/down keep to the column under the current key.
	void MoveKey(int dx, int dy)
	{
		const OskKey &k = keys[keyCursor];
		int row = k.row, mid = k.col * 2 + k.w;	// in half columns
		if (dx)
		{
			int col = dx < 0 ? k.col - 1 : k.col + k.w;
			if (col < 0) col = OSK_COLS - 1;
			if (col >= OSK_COLS) col = 0;
			for (int pass = 0; pass < OSK_COLS; pass++)
			{
				for (size_t i = 0; i < keys.size(); i++)
					if (keys[i].row == row && col >= keys[i].col && col < keys[i].col + keys[i].w) { keyCursor = (int)i; return; }
				col = (col + (dx < 0 ? OSK_COLS - 1 : 1)) % OSK_COLS;
			}
			return;
		}
		int rows = 6;
		row = (row + dy + rows) % rows;
		int best = -1, bestDist = 1 << 30;
		for (size_t i = 0; i < keys.size(); i++)
		{
			if (keys[i].row != row) continue;
			int d = abs(keys[i].col * 2 + keys[i].w - mid);
			if (d < bestDist) { bestDist = d; best = (int)i; }
		}
		if (best >= 0) keyCursor = best;
	}

	int Count(int l) const { return l == 0 ? (int)iwads.size() : (int)mods.size(); }

	int ModOrder(int i) const
	{
		auto it = std::find(chosenMods.begin(), chosenMods.end(), i);
		return it == chosenMods.end() ? 0 : (int)(it - chosenMods.begin()) + 1;
	}

	void Activate(int l, int i)
	{
		if (i < 0 || i >= Count(l)) return;
		if (l == 0) chosenIwad = i;
		else
		{
			auto it = std::find(chosenMods.begin(), chosenMods.end(), i);
			if (it == chosenMods.end()) chosenMods.push_back(i);
			else chosenMods.erase(it);
		}
	}

	void ClampScroll(int l)
	{
		ListState &s = list[l];
		int n = Count(l);
		if (s.cursor >= n) s.cursor = n - 1;
		if (s.cursor < 0) s.cursor = 0;
		int maxScroll = std::max(0, n - VISIBLE_ROWS);
		if (s.scroll > maxScroll) s.scroll = maxScroll;
		if (s.scroll < 0) s.scroll = 0;
	}

	void MoveCursor(int l, int delta)
	{
		ListState &s = list[l];
		if (Count(l) == 0) return;
		s.cursor += delta;
		ClampScroll(l);
		if (s.cursor < s.scroll) s.scroll = s.cursor;
		if (s.cursor >= s.scroll + VISIBLE_ROWS) s.scroll = s.cursor - VISIBLE_ROWS + 1;
	}

	// Focus 0 and 1 always refer to the two file lists.
	void Focus(int target)
	{
		focus = target;
		if (target < 2)
		{
			MoveCursor(target,0);
		}
	}

	void Navigate(int dx, int dy)
	{
		if (focus<2)
		{
			if (dx) Focus(dx<0 ? 0 : 1);
			else if (dy<0 && list[focus].cursor==0)
				Focus(focus==1 ? F_CLEAR : F_SETTINGS);
			else if (dy>0 && list[focus].cursor+1>=Count(focus))
				Focus(focus==0 ? F_ARGS : F_RUN);
			else MoveCursor(focus,dy);
		}
		else if (focus==F_SETTINGS) Focus(dy<0 ? F_RUN : dx<0 ? 0 : F_CLEAR);
		else if (focus==F_CLEAR) Focus(dy<0 ? F_SETTINGS : dx<0 ? 0 : 1);
		else if (dx) Focus(dx<0 ? F_ARGS : F_RUN);
		else if (dy>0) Focus(F_SETTINGS);
		else Focus(focus==F_ARGS ? 0 : 1);
	}

	bool Select()
	{
		switch (focus)
		{
		case F_SETTINGS: OpenSettings(); break;
		case F_CLEAR: chosenMods.clear(); break;
		case F_ARGS: editing = true; break;
		case F_RUN: return CanRun();
		default: Activate(focus, list[focus].cursor); break;
		}
		return false;
	}

	bool CanRun() const { return chosenIwad >= 0; }
};

static void DrawPanel(const Launcher &L, int l)
{
	int x = PANEL_X[l];
	bool active = L.focus == l;
	FillRect(x, PANEL_Y, PANEL_W, PANEL_H, active ? COL_PANEL_ACT : COL_PANEL);
	FrameRect(x, PANEL_Y, PANEL_W, PANEL_H, 2, active ? COL_BORDER_ACT : COL_BORDER);

	std::string title = l == 0 ? "GAME (IWAD)" : "MODS";
	DrawText(x + 14, PANEL_Y + 8, title, 2.0f, active ? COL_TEXT : COL_DIM);
	if (l == 1)
	{
		char buf[32];
		snprintf(buf, sizeof buf, "%d selected", (int)L.chosenMods.size());
		DrawText(CLEAR_X - 16 - TextWidth(buf,1.f), PANEL_Y + 14, buf, 1.f, COL_DIM);
		FillRect(CLEAR_X, CLEAR_Y, CLEAR_W, CLEAR_H, L.focus==F_CLEAR ? COL_CURSOR : COL_PANEL_ACT);
		FrameRect(CLEAR_X, CLEAR_Y, CLEAR_W, CLEAR_H, 2, L.focus==F_CLEAR ? COL_CHOSEN : COL_BORDER);
		DrawText(CLEAR_X+(CLEAR_W-TextWidth("Clear all",1.5f))/2,CLEAR_Y+8,"Clear all",1.5f,COL_TEXT);
	}

	int n = L.Count(l);
	if (n == 0)
	{
		if (l == 0)
		{
			DrawText(x + 14, LIST_Y + 8, "No IWAD found.", ROW_SCALE, COL_CHOSEN);
			DrawText(x + 14, LIST_Y + 48, "Copy doom.wad, doom2.wad,", 1.0f, COL_DIM);
			DrawText(x + 14, LIST_Y + 68, "heretic.wad, freedoom2.wad ... to", 1.0f, COL_DIM);
			DrawText(x + 14, LIST_Y + 88, "ux0:data/lzdoom/", 1.0f, COL_TEXT);
		}
		else
		{
			DrawText(x + 14, LIST_Y + 8, "No mods found.", ROW_SCALE, COL_DIM);
			DrawText(x + 14, LIST_Y + 48, "Put .pk3 .wad .zip .deh files in", 1.0f, COL_DIM);
			DrawText(x + 14, LIST_Y + 68, "ux0:data/lzdoom/mods/", 1.0f, COL_TEXT);
		}
		return;
	}

	const ListState &s = L.list[l];
	for (int r = 0; r < VISIBLE_ROWS; r++)
	{
		int i = s.scroll + r;
		if (i >= n) break;
		const LauncherFile &f = l == 0 ? L.iwads[i] : L.mods[i];
		int y = LIST_Y + r * ROW_H;

		if (active && i == s.cursor) FillRect(x + 6, y, PANEL_W - 12 - 8, ROW_H - 4, COL_CURSOR);

		bool chosen;
		std::string mark;
		if (l == 0)
		{
			chosen = L.chosenIwad == i;
			mark = chosen ? "(*)" : "( )";
		}
		else
		{
			int order = L.ModOrder(i);
			chosen = order > 0;
			char buf[16];
			if (order > 9) snprintf(buf, sizeof buf, "%d", order);
			else if (order > 0) snprintf(buf, sizeof buf, "[%d]", order);
			else snprintf(buf, sizeof buf, "[ ]");
			mark = buf;
		}
		uint32_t c = chosen ? COL_CHOSEN : COL_TEXT;
		DrawText(x + 14, y + 8, mark, ROW_SCALE, c);
		DrawText(x + 66, y + 8, FitPixels(f.name, PANEL_W-158, ROW_SCALE), ROW_SCALE, c);
		std::string size = SizeText(f.size);
		DrawText(x + PANEL_W - 22 - TextWidth(size, 1.0f), y + 12, size, 1.0f, COL_DIM);
	}

	// Scroll bar
	if (n > VISIBLE_ROWS)
	{
		int trackY = LIST_Y, trackH = VISIBLE_ROWS * ROW_H - 4;
		int barH = std::max(24, trackH * VISIBLE_ROWS / n);
		int barY = trackY + (trackH - barH) * s.scroll / (n - VISIBLE_ROWS);
		FillRect(x + PANEL_W - 10, trackY, 4, trackH, COL_BORDER);
		FillRect(x + PANEL_W - 10, barY, 4, barH, COL_DIM);
	}
}

static void DrawLauncher(const Launcher &L)
{
	FillRect(0, 0, SCR_W, SCR_H, COL_BG);

	DrawText(16, 10, "LZDoom", 2.5f, COL_TITLE);
	DrawText(16 + TextWidth("LZDoom", 2.5f) + 14, 22, "for PS Vita", 1.5f, COL_DIM);
	if (!Vita_CardOK())
	{
		DrawText(330, 10, "Storage error", 1.0f, COL_TITLE);
		DrawText(330, 32, "Cache and settings writes stopped", 1.0f, COL_CHOSEN);
	}
	else if (!L.lastError.empty())
	{
		// The previous run stopped with a fatal error: say so where it is seen.
		int ex = 330, ew = SET_X - 12 - ex;
		FillRect(ex, 6, ew, 50, RGB(90, 20, 16));
		FrameRect(ex, 6, ew, 50, 2, COL_TITLE);
		DrawText(ex + 10, 10, "Last run stopped with an error:", 1.0f, COL_CHOSEN);
		std::string msg = L.lastError;
		for (auto &ch : msg) if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
		DrawText(ex + 10, 32, FitPixels(msg,ew-20,1.f), 1.0f, COL_TEXT);
	}
	else if (!L.message.empty())
	{
		int ex = 330, ew = SET_X - 12 - ex;
		FillRect(ex, 6, ew, 50, RGB(20, 64, 36));
		FrameRect(ex, 6, ew, 50, 2, COL_RUN_EDGE);
		// Two lines of up to (ew - 20) / 8 characters.
		int per = (ew - 20) / CharW(1.0f);
		std::string msg = L.message;
		size_t cut = msg.size();
		if ((int)cut > per)
		{
			cut = msg.rfind(' ', per);
			if (cut == std::string::npos || cut == 0) cut = per;
		}
		DrawText(ex + 10, 12, FitPixels(msg.substr(0,cut),ew-20,1.f), 1.0f, COL_TEXT);
		if (cut < msg.size())
		{
			std::string rest = msg.substr(cut);
			if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
			DrawText(ex + 10, 32, FitPixels(rest,ew-20,1.f), 1.0f, COL_TEXT);
		}
	}
	else
	{
		std::string ver = "v" VITA_PORT_VERSION "  (LZDoom 3.88b)";
		DrawText(SET_X - 14 - TextWidth(ver, 1.0f), 26, ver, 1.0f, COL_DIM);
	}
	FillRect(SET_X, SET_Y, SET_W, SET_H, COL_PANEL);
	FrameRect(SET_X, SET_Y, SET_W, SET_H, 2, L.focus==F_SETTINGS ? COL_CHOSEN : COL_BORDER);
	DrawText(SET_X + (SET_W - TextWidth("SETTINGS", 1.5f)) / 2, SET_Y + 12, "SETTINGS", 1.5f, COL_TEXT);

	DrawPanel(L, 0);
	DrawPanel(L, 1);

	// Hints
	int hy = PANEL_Y + PANEL_H + 4;
	DrawText(16, hy,      "D-pad: move  X: select  L/R: switch list  Square: clear mods", 1.0f, COL_DIM);
	DrawText(16, hy + 18, "Circle: arguments  Start: run  Select: settings", 1.0f, COL_DIM);

	// Extra arguments
	FillRect(ARGS_X, ARGS_Y, ARGS_W, ARGS_H, COL_PANEL);
	FrameRect(ARGS_X, ARGS_Y, ARGS_W, ARGS_H, 2, L.focus==F_ARGS ? COL_CHOSEN : COL_BORDER);
	DrawText(ARGS_X + 10, ARGS_Y + 10, "ARGS", 1.5f, COL_DIM);
	{
		int tx = ARGS_X + 10 + TextWidth("ARGS ", 1.5f);
		if (L.extraArgs.empty())
			DrawText(tx, ARGS_Y + 14, "none - tap or press Circle to add", 1.0f, COL_DIM);
		else
		{
			std::string t = FitPixels(L.extraArgs,ARGS_X+ARGS_W-tx-12,1.5f,true);
			DrawText(tx, ARGS_Y + 10, t, 1.5f, COL_CHOSEN);
		}
	}


	// RUN button
	bool can = L.CanRun();
	FillRect(RUN_X, RUN_Y, RUN_W, RUN_H, can ? COL_RUN : COL_RUN_OFF);
	FrameRect(RUN_X, RUN_Y, RUN_W, RUN_H, 3, L.focus==F_RUN ? COL_CHOSEN : can ? COL_RUN_EDGE : COL_BORDER);
	std::string run = "RUN";
	DrawText(RUN_X + (RUN_W - TextWidth(run, 2.5f)) / 2, RUN_Y + (RUN_H - 40) / 2, run, 2.5f, can ? COL_TEXT : COL_DIM);
}

static void SettingRect(int i, int &x, int &y, int &w, int &h)
{
	x = SROW_X; y = SROW_Y + i * (SROW_H + SROW_GAP); w = SROW_W; h = SROW_H;
}

static std::string GameLine(const Launcher &L)
{
	if (L.chosenIwad < 0) return "";
	std::string line = L.iwads[L.chosenIwad].name;
	if (!L.chosenMods.empty())
	{
		char buf[32];
		snprintf(buf, sizeof buf, " + %d mod%s", (int)L.chosenMods.size(), L.chosenMods.size() > 1 ? "s" : "");
		line += buf;
	}
	return line;
}

static void DrawSettings(const Launcher &L)
{
	FillRect(0, 0, SCR_W, SCR_H, COL_BG);
	DrawText(16, 10, "Settings", 2.5f, COL_TITLE);

	// Sound cache status
	FillRect(16, 64, SCR_W - 32, 68, COL_PANEL);
	FrameRect(16, 64, SCR_W - 32, 68, 2, COL_BORDER);
	DrawText(30, 74, "Sound cache", 1.5f, COL_TEXT);
	char status[96];
	if (!L.cacheKnown) snprintf(status, sizeof status, "Checking sound cache...");
	else if (L.cacheSounds > 0)
		snprintf(status, sizeof status, "%d decoded sounds, %.0f MB on the card", L.cacheSounds, L.cacheBytes / (1024.0 * 1024.0));
	else
		snprintf(status, sizeof status, "Empty");
	DrawText(30, 104, status, 1.0f, COL_CHOSEN);
	DrawText(SCR_W - 30 - TextWidth("ux0:data/lzdoom/cache/sounds.pak", 1.0f), 104, "ux0:data/lzdoom/cache/sounds.pak", 1.0f, COL_DIM);

	for (int i = 0; i < SET_COUNT; i++)
	{
		int x, y, w, h;
		SettingRect(i, x, y, w, h);
		bool cur = i == L.setCursor;
		bool enabled = i != SET_BUILD || L.CanRun();
		FillRect(x, y, w, h, cur ? COL_CURSOR : COL_PANEL);
		FrameRect(x, y, w, h, 2, cur ? COL_CHOSEN : COL_BORDER);
		const char *title = "", *sub = "";
		std::string subText;
		switch (i)
		{
		case SET_BUILD:
			title = "Build sound cache";
			subText = L.CanRun() ? "For " + GameLine(L) + ": decodes every sound now, so none stalls the game later."
				: "Choose a game first.";
			break;
		case SET_DELETE:
			title = L.deleteArmed ? "Delete sound cache - tap or press X again" : "Delete sound cache";
			subText = "Frees the space. Sounds are decoded again as they play.";
			break;
		case SET_QUIT:
			title = "Quit LZDoom";
			subText = "Back to the LiveArea.";
			break;
		case SET_BACK:
			title = "Back";
			subText = "";
			break;
		}
		(void)sub;
		uint32_t tc = !enabled ? COL_DIM : (i == SET_DELETE && L.deleteArmed ? COL_TITLE : COL_TEXT);
		DrawText(x + 16, y + (subText.empty() ? 27 : 14), title, 1.5f, tc);
		if (!subText.empty()) DrawText(x + 16, y + 46, FitPixels(subText,w-32,1.f), 1.0f, COL_DIM);
	}

	DrawText(16, SCR_H - 24, "D-pad: move   X: select   Circle: back", 1.0f, COL_DIM);
}

static void DrawKeyboard(const Launcher &L)
{
	FillRect(0, 0, SCR_W, SCR_H, COL_BG);
	DrawText(16, 10, "Command-line arguments", 2.0f, COL_TITLE);
	DrawText(16, 46, "Added after the game and mods, e.g.  -warp 1 3  -skill 4  -fast", 1.0f, COL_DIM);

	// Text field, showing the end when it is long; a block marks the cursor.
	int fx = 16, fy = 70, fw = SCR_W - 32, fh = 56;
	FillRect(fx, fy, fw, fh, COL_PANEL_ACT);
	FrameRect(fx, fy, fw, fh, 2, COL_BORDER_ACT);
	std::string t = FitPixels(L.extraArgs,fw-44,2.f,true);
	DrawText(fx + 12, fy + 12, t, 2.0f, COL_TEXT);
	FillRect(fx + 12 + TextWidth(t, 2.0f), fy + 12, CharW(2.0f), 32, COL_CHOSEN);

	for (size_t i = 0; i < L.keys.size(); i++)
	{
		const OskKey &k = L.keys[i];
		int x, y, w, h;
		KeyRect(k, x, y, w, h);
		bool cur = (int)i == L.keyCursor;
		uint32_t bg = k.type == KEY_DONE ? COL_RUN : (k.type == KEY_TEXT ? COL_PANEL_ACT : COL_PANEL);
		FillRect(x, y, w, h, cur ? COL_CURSOR : bg);
		FrameRect(x, y, w, h, 2, cur ? COL_CHOSEN : (k.type == KEY_DONE ? COL_RUN_EDGE : COL_BORDER));
		float sc = (k.type == KEY_CHAR && k.w == 1) ? 2.0f : 1.5f;
		if (TextWidth(k.label, sc) > w - 8) sc = 1.0f;
		DrawText(x + (w - TextWidth(k.label, sc)) / 2, y + (h - (int)(16 * sc)) / 2, k.label, sc, k.type == KEY_TEXT ? COL_CHOSEN : COL_TEXT);
	}

	DrawText(16, SCR_H - 24, "X: type   Square: delete   Triangle: space   Start/Circle: done", 1.0f, COL_DIM);
}

static const int BAR_W = 600, BAR_H = 26;
static const int BAR_X = (SCR_W - BAR_W) / 2, BAR_Y = SCR_H / 2 + 56;

// The part of the loading screen that changes: bar, percentage, stage name.
static void DrawLoadingProgress(float fraction, const char *stage)
{
	if (fraction < 0) fraction = 0;
	if (fraction > 1) fraction = 1;
	// Leave both buffers' static outlines untouched during progress updates.
	int filled = (int)(BAR_W * fraction);
	FillRect(BAR_X, BAR_Y, filled, BAR_H, COL_TITLE);
	FillRect(BAR_X + filled, BAR_Y, BAR_W - filled, BAR_H, RGB(0, 0, 0));
	FillRect(0, BAR_Y + BAR_H + 8, SCR_W, 54, RGB(0, 0, 0));
	char pct[16];
	snprintf(pct, sizeof pct, "%d%%", (int)(fraction * 100 + 0.5f));
	DrawText(BAR_X + BAR_W - TextWidth(pct, 1.5f), BAR_Y + BAR_H + 10, pct, 1.5f, COL_TEXT);
	if (stage) DrawText(BAR_X, BAR_Y + BAR_H + 10, FitPixels(stage,BAR_W-88,1.5f), 1.5f, COL_DIM);
}

static void DrawLoading(const Launcher &L)
{
	FillRect(0, 0, SCR_W, SCR_H, RGB(0, 0, 0));
	std::string msg = L.build ? "Building sound cache..." : "Loading...";
	DrawText((SCR_W - TextWidth(msg, 2.5f)) / 2, SCR_H / 2 - 50, msg, 2.5f, COL_TEXT);
	// Three bright pixels and a two-pixel gap on every side of the fill.
	FrameRect(BAR_X - 5, BAR_Y - 5, BAR_W + 10, BAR_H + 10, 3, RGB(148, 160, 184));
	DrawLoadingProgress(0, "Starting");
	if (L.chosenIwad >= 0)
	{
		std::string line = L.iwads[L.chosenIwad].name;
		if (!L.chosenMods.empty())
		{
			char buf[32];
			snprintf(buf, sizeof buf, " + %d mod%s", (int)L.chosenMods.size(), L.chosenMods.size() > 1 ? "s" : "");
			line += buf;
		}
		line = FitPixels(line,SCR_W-48,1.5f);
		DrawText((SCR_W - TextWidth(line, 1.5f)) / 2, SCR_H / 2 + 10, line, 1.5f, COL_DIM);
	}
}

// ---------------------------------------------------------------------------
// Remembered selection
// ---------------------------------------------------------------------------

static void LoadSelection(Launcher &L)
{
	FILE *f = fopen(VITA_LAUNCHER_CFG, "r");
	if (!f) { if (errno != ENOENT) Vita_CardError(); return; }
	char line[1024];
	while (fgets(line, sizeof line, f))
	{
		size_t len = strlen(line);
		while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
		if (!strncmp(line, "iwad=", 5))
		{
			for (size_t i = 0; i < L.iwads.size(); i++)
				if (L.iwads[i].path == line + 5) L.chosenIwad = (int)i;
		}
		else if (!strncmp(line, "args=", 5))
		{
			L.extraArgs = line + 5;
			if (L.extraArgs.size() > MAX_ARGS_LEN) L.extraArgs.resize(MAX_ARGS_LEN);
		}
		else if (!strncmp(line, "mod=", 4))
		{
			for (size_t i = 0; i < L.mods.size(); i++)
				if (L.mods[i].path == line + 4 && L.ModOrder((int)i) == 0) L.chosenMods.push_back((int)i);
		}
	}
	if (ferror(f)) Vita_CardError();
	fclose(f);
}

static void SaveSelection(const Launcher &L)
{
	std::string data;
	if (!L.extraArgs.empty()) data += "args=" + L.extraArgs + "\n";
	if (L.chosenIwad >= 0) data += "iwad=" + L.iwads[L.chosenIwad].path + "\n";
	for (int i : L.chosenMods) data += "mod=" + L.mods[i].path + "\n";
	Vita_CommitFile(VITA_LAUNCHER_CFG, data.data(), data.size());
}

// ---------------------------------------------------------------------------
// Display buffers
// ---------------------------------------------------------------------------

struct DisplayBuffer
{
	SceUID uid = -1;
	uint32_t *base = nullptr;
};

static bool AllocDisplay(DisplayBuffer &b)
{
	// CDRAM blocks must be a multiple of 256 KB.
	SceSize size = (SCR_W * SCR_H * 4 + 0x3FFFF) & ~0x3FFFF;
	b.uid = sceKernelAllocMemBlock("lzdoom_launcher_fb", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, size, nullptr);
	if (b.uid < 0) return false;
	void *base = nullptr;
	if (sceKernelGetMemBlockBase(b.uid, &base) < 0)
	{
		sceKernelFreeMemBlock(b.uid);
		b.uid = -1;
		return false;
	}
	b.base = (uint32_t *)base;
	return true;
}

static bool ShowBuffer(const DisplayBuffer &b)
{
	SceDisplayFrameBuf param = {};
	param.size = sizeof(param);
	param.base = b.base;
	param.pitch = SCR_W;
	param.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
	param.width = SCR_W;
	param.height = SCR_H;
	return sceDisplaySetFrameBuf(&param, SCE_DISPLAY_SETBUF_NEXTFRAME) >= 0;
}

// ---------------------------------------------------------------------------
// Main loop
// ---------------------------------------------------------------------------

static void LoadFont(const Launcher &L)
{
	FILE *f = fopen(VITA_APP_DIR "launcher_font.bin", "rb");
	if (!f) return;
	haveFont = fread(font, 1, sizeof font, f) == sizeof font;
	auto collect = [](const std::string &s) {
		for (size_t i=0;i<s.size();)
		{
			unsigned ch=NextChar(s,i);
			if (ch>=128) hangul[ch] = {};
		}
	};
	for (auto &file:L.iwads) collect(file.name);
	for (auto &file:L.mods) collect(file.name);
	collect(L.message);
	collect(L.lastError);
	collect(L.extraArgs);
	for (auto &entry:hangul)
	{
		auto &g=entry.second;
		if (!fseek(f,sizeof font+(entry.first-0xac00)*g.size(),SEEK_SET))
			fread(g.data(),1,g.size(),f);
	}
	fclose(f);
}

// Runs a settings row. Returns 1 to start the cache build, 2 to quit.
static int ActivateSetting(Launcher &L, int i)
{
	switch (i)
	{
	case SET_BUILD:
		if (!L.CanRun()) return 0;
		L.build = true;
		L.settings = false;
		return 1;
	case SET_DELETE:
		if (!L.deleteArmed) { L.deleteArmed = true; return 0; }
		VitaSndCache_DeleteAll();
		Vita_SyncCard();
		L.deleteArmed = false;
		L.cacheKnown = VitaSndCache_PeekStats(L.cacheSounds, L.cacheBytes);
		return 0;
	case SET_QUIT:
		return 2;
	case SET_BACK:
		L.settings = false;
		return 0;
	}
	return 0;
}

// Which list row (or the RUN button) is under a touch point.
enum { HIT_NONE, HIT_ROW, HIT_RUN, HIT_PANEL, HIT_CLEAR, HIT_ARGS, HIT_KEY, HIT_SETTINGS, HIT_SETROW };
static int HitTest(const Launcher &L, int tx, int ty, int &list, int &index)
{
	if (L.settings)
	{
		for (int i = 0; i < SET_COUNT; i++)
		{
			int x, y, w, h;
			SettingRect(i, x, y, w, h);
			if (tx >= x && tx < x + w && ty >= y && ty < y + h) { index = i; return HIT_SETROW; }
		}
		return HIT_NONE;
	}
	if (L.editing)
	{
		for (size_t i = 0; i < L.keys.size(); i++)
		{
			int x, y, w, h;
			KeyRect(L.keys[i], x, y, w, h);
			if (tx >= x && tx < x + w && ty >= y && ty < y + h) { index = (int)i; return HIT_KEY; }
		}
		return HIT_NONE;
	}
	if (tx>=CLEAR_X && tx<CLEAR_X+CLEAR_W && ty>=CLEAR_Y && ty<CLEAR_Y+CLEAR_H) return HIT_CLEAR;
	if (tx >= ARGS_X && tx < ARGS_X + ARGS_W && ty >= ARGS_Y && ty < ARGS_Y + ARGS_H) return HIT_ARGS;
	if (tx >= SET_X && tx < SET_X + SET_W && ty >= SET_Y && ty < SET_Y + SET_H) return HIT_SETTINGS;
	if (tx >= RUN_X && tx < RUN_X + RUN_W && ty >= RUN_Y && ty < RUN_Y + RUN_H) return HIT_RUN;
	for (int l = 0; l < 2; l++)
	{
		if (tx < PANEL_X[l] || tx >= PANEL_X[l] + PANEL_W || ty < PANEL_Y || ty >= PANEL_Y + PANEL_H) continue;
		list = l;
		if (ty >= LIST_Y && ty < LIST_Y + VISIBLE_ROWS * ROW_H)
		{
			int i = L.list[l].scroll + (ty - LIST_Y) / ROW_H;
			if (i < L.Count(l))
			{
				index = i;
				return HIT_ROW;
			}
		}
		return HIT_PANEL;
	}
	return HIT_NONE;
}

// ---------------------------------------------------------------------------
// Loading progress (after RUN, until the engine's first frame)
//
// The engine prints a line as it enters each start-up stage ("W_Init: ...",
// "LoadActors: ..."); Vita_LoadingNotify sees those lines. How long each stage
// took is saved per game + mod combination, so from the second start on the
// bar follows the real timings. The first start uses rough default weights.
// A thread redraws the bar ten times a second, because the main thread is
// busy for many seconds inside single stages (Brutal Doom: ~15 s of
// LoadActors).
// ---------------------------------------------------------------------------

struct LoadStage { const char *prefix; const char *label; float weight; };
static const LoadStage LoadStages[] =
{
	{ nullptr,              "Starting",                   2 },
	{ "M_LoadDefaults",     "Loading settings",           1 },
	{ "W_Init",             "Opening game files",         8 },
	{ "I_Init",             "Starting up",                1 },
	{ "S_Init",             "Starting sound",             3 },
	{ "ST_Init",            "Starting up",                1 },
	{ "S_InitData",         "Loading sound definitions",  2 },
	{ "G_ParseMapInfo",     "Loading map definitions",    2 },
	{ "Texman.Init",        "Loading textures",           8 },
	{ "ParseTeamInfo",      "Loading definitions",        1 },
	{ "LoadActors",         "Loading actor definitions", 55 },
	{ "R_Init",             "Starting renderer",          6 },
	{ "DecalLibrary",       "Loading decals",             2 },
	{ "M_Init",             "Building menus",             2 },
	{ "P_Init",             "Starting game engine",       2 },
	{ "ParseSBarInfo",      "Loading status bar",         2 },
	{ "D_CheckNetGame",     "Almost done",                1 },
	{ "Using video driver", "Starting graphics",          3 },
};
static const int NumLoadStages = sizeof(LoadStages) / sizeof(LoadStages[0]);
static const char LoadProfileFile[] = VITA_DATA_DIR "cache/loadtimes.txt";

static DisplayBuffer LoadingBuffer, LoadingBack;
// Never wait for a display interrupt while holding a lock. Check both the
// active and queued frame before drawing into or freeing a launcher buffer.
static bool DisplayReleased(const DisplayBuffer &b)
{
	if (b.uid < 0) return true;
	if (Vita_Paused()) return false;
	SceDisplayFrameBuf current = {}, next = {};
	current.size = next.size = sizeof current;
	return sceDisplayGetFrameBuf(&current, SCE_DISPLAY_SETBUF_IMMEDIATE) >= 0 &&
		sceDisplayGetFrameBuf(&next, SCE_DISPLAY_SETBUF_NEXTFRAME) >= 0 &&
		current.base != b.base && next.base != b.base;
}
// Use the frame counter instead of an unbounded wait, including the
// launcher frame where RUN is pressed. Do not recycle a pending buffer.
static bool PresentLauncher(const DisplayBuffer &b)
{
	if (Vita_Paused() || !ShowBuffer(b)) return false;
	const int start = sceDisplayGetVcount();
	for (int i = 0; i < 35 && !Vita_Paused(); ++i)
	{
		sceKernelDelayThread(1000);
		if (sceDisplayGetVcount() != start) return true;
	}
	return false;
}
static std::atomic<bool> HandOff(false);

// Both buffers already contain the static loading screen. Never clear the
// progress strip on the buffer being scanned out. Only the progress thread presents frames.
static void PresentProgress(float fraction, const char *label)
{
	if (!LoadingBack.base || !DisplayReleased(LoadingBack)) return;
	fb = LoadingBack.base;
	DrawLoadingProgress(fraction, label);
	if (!HandOff && !Vita_Paused() && ShowBuffer(LoadingBack))
		std::swap(LoadingBuffer, LoadingBack);
}

static void ReleaseLoadingBack()
{
	if (!DisplayReleased(LoadingBack)) return;
	if (LoadingBack.uid >= 0) sceKernelFreeMemBlock(LoadingBack.uid);
	LoadingBack = DisplayBuffer();
}
// Detached: if the engine dies during start-up the thread must not keep the
// process from exiting (a joinable std::thread would call std::terminate).
static std::atomic<bool> LoadingRunning(false);
static std::atomic<bool> LoadingThreadDone(true);
static std::atomic<int> LoadingStage(0);
static uint64_t LoadingKey;
static SceUInt64 LoadingStart;
static SceUInt64 StageStartUS[NumLoadStages];		// when each stage began (0 = not seen)
static float ExpectedStart[NumLoadStages + 1];		// expected start, as a fraction of the total
static float ExpectedTotalUS;
// Building the sound cache: start-up fills the first part of the bar, the
// build (reported by Vita_LoadingSetProgress) the rest.
static float InitShare = 1;
static std::atomic<bool> OverrideOn(false);
static std::atomic<int> OverridePermille(0);
static std::mutex OverrideLock;
static char OverrideLabel[64];

static SceUInt64 NowUS() { return sceKernelGetProcessTimeWide(); }

// The launcher's screen is replaced as soon as the engine starts its
// graphics (the last stage), so that moment is 100%. Rescales the expected
// timeline (which runs to the engine's first frame) to end there.
static void EndBarAtGraphicsStart()
{
	const int last = NumLoadStages - 1;
	float end = ExpectedStart[last];
	if (end <= 0.01f) return;
	for (int i = 0; i < last; i++) ExpectedStart[i] /= end;
	ExpectedStart[last] = ExpectedStart[NumLoadStages] = 1;
	ExpectedTotalUS *= end;
}

static void LoadProfile()
{
	// Defaults: cumulative weights, about 20 s in all.
	float sum = 0;
	for (int i = 0; i < NumLoadStages; i++) sum += LoadStages[i].weight;
	float acc = 0;
	for (int i = 0; i < NumLoadStages; i++) { ExpectedStart[i] = acc / sum; acc += LoadStages[i].weight; }
	ExpectedStart[NumLoadStages] = 1;
	ExpectedTotalUS = 20e6f;

	FILE *f = fopen(LoadProfileFile, "r");
	if (!f)
	{
		if (errno != ENOENT) Vita_CardError();
		EndBarAtGraphicsStart();
		return;
	}
	char line[1024];
	while (fgets(line, sizeof line, f))
	{
		unsigned long long key;
		int pos = 0;
		if (sscanf(line, "%llx%n", &key, &pos) != 1 || key != LoadingKey) continue;
		// "<key> <total ms> <stage 0 start ms> <stage 1 start ms> ..." (-1 = not seen)
		const char *p = line + pos;
		long total, t[NumLoadStages];
		int n = 0;
		if (sscanf(p, "%ld%n", &total, &pos) != 1 || total <= 0) break;
		p += pos;
		for (; n < NumLoadStages && sscanf(p, "%ld%n", &t[n], &pos) == 1; n++) p += pos;
		if (n != NumLoadStages) break;
		// Stages that did not show up get the start of the next one that did.
		long next = total;
		for (int i = NumLoadStages - 1; i >= 0; i--)
		{
			if (t[i] < 0) t[i] = next; else next = t[i];
			ExpectedStart[i] = (float)t[i] / total;
		}
		ExpectedTotalUS = total * 1000.0f;
		break;
	}
	if (ferror(f)) Vita_CardError();
	fclose(f);
	EndBarAtGraphicsStart();
}

static void SaveProfile()
{
	SceUInt64 total = NowUS() - LoadingStart;
	if (total == 0) return;
	Vita_Log("Loading to first frame: %.2f s", total/1e6);
	if (!Vita_CanWrite()) return;
	std::vector<std::string> keep;
	if (FILE *f = fopen(LoadProfileFile, "r"))
	{
		char line[1024];
		while (fgets(line, sizeof line, f))
		{
			unsigned long long key;
			if (sscanf(line, "%llx", &key) == 1 && key != LoadingKey) keep.push_back(line);
		}
		if (ferror(f)) Vita_CardError();
		fclose(f);
	}
	else if (errno != ENOENT) Vita_CardError();
	if (keep.size() > 50) keep.erase(keep.begin(), keep.begin() + (keep.size() - 50));
	std::string data;
	for (auto &l : keep) data += l;
	char field[64];
	snprintf(field, sizeof field, "%016llx %ld", (unsigned long long)LoadingKey, (long)(total / 1000));
	data += field;
	for (int i = 0; i < NumLoadStages; i++)
	{
		snprintf(field, sizeof field, " %ld", StageStartUS[i] ? (long)((StageStartUS[i] - LoadingStart) / 1000) : -1L);
		data += field;
	}
	data += '\n';
	Vita_CommitFile(LoadProfileFile, data.data(), data.size());
}

// Fraction done: where the current stage starts in the expected timeline,
// plus how far into the stage its expected length says we are (held at 95%
// of the stage, so a slow stage waits instead of running ahead).
static float LoadingFraction(int k)
{
	if (k >= NumLoadStages - 1) return 1;
	float start = ExpectedStart[k];
	int next = k + 1;
	while (next < NumLoadStages && ExpectedStart[next] <= start) next++;
	float span = ExpectedStart[next] - start;
	float stageUS = span * ExpectedTotalUS;
	float into = stageUS > 0 ? (NowUS() - StageStartUS[k]) / stageUS : 1;
	if (into > 0.95f) into = 0.95f;
	return start + span * into;
}

static void LoadingThreadMain()
{
	float shown = 0;
	while (LoadingRunning.load() && !HandOff)
	{
		float f;
		char label[64];
		if (OverrideOn.load())
		{
			f = InitShare + (1 - InitShare) * OverridePermille.load() / 1000.f;
			std::lock_guard<std::mutex> lock(OverrideLock);
			memcpy(label, OverrideLabel, sizeof label);
		}
		else
		{
			const int stage = LoadingStage.load();
			f = LoadingFraction(stage) * InitShare;
			snprintf(label, sizeof label, "%s", LoadStages[stage].label);
		}
		if (f < shown) f = shown;	// never move backwards
		shown = f;
		if (!HandOff && LoadingRunning.load() && !Vita_Paused()) PresentProgress(f, label);
		for (int i = 0; i < 10 && !HandOff; ++i) sceKernelDelayThread(10000);
	}
	LoadingThreadDone = true;
}

void Vita_LoadingSetProgress(float fraction, const char *label)
{
	if (fraction < 0) fraction = 0;
	if (fraction > 1) fraction = 1;
	{
		std::lock_guard<std::mutex> lock(OverrideLock);
		snprintf(OverrideLabel, sizeof OverrideLabel, "%s", label ? label : "");
	}
	OverridePermille = (int)(fraction * 1000);
	OverrideOn = true;
}

static void StartLoadingProgress(uint64_t key, bool build)
{
	InitShare = build ? 0.25f : 1.f;
	Vita_SetStartup(true);
	LoadingKey = key;
	LoadingStart = NowUS();
	memset(StageStartUS, 0, sizeof(StageStartUS));
	StageStartUS[0] = LoadingStart;
	LoadingStage = 0;
	LoadProfile();
	LoadingRunning = true;
	LoadingThreadDone = false;
	try { std::thread(LoadingThreadMain).detach(); }
	catch (const std::system_error &) { LoadingThreadDone = true; }
}

void Vita_LoadingNotify(const char *text)
{
	if (!LoadingRunning.load() || text == nullptr) return;
	int cur = LoadingStage.load();
	for (int i = cur + 1; i < NumLoadStages; i++)
	{
		const char *p = LoadStages[i].prefix;
		if (p && !strncmp(text, p, strlen(p)))
		{
			StageStartUS[i] = NowUS();
			LoadingStage = i;
			if (i == NumLoadStages - 1)
			{
				HandOff = true;
				// A stalled display must not hold up renderer initialization.
				for (int n = 0; n < 40 && !LoadingThreadDone; ++n) sceKernelDelayThread(1000);
				if (LoadingThreadDone) ReleaseLoadingBack();
			}
			return;
		}
	}
}

void Vita_LoadingDone()
{
	static bool pending = true;
	if (!pending) return;
	Vita_SetStartup(false);
	HandOff = true;
	if (LoadingRunning.exchange(false) && Vita_CanWrite())
	{
		SaveProfile();
		if (fflush(stdout)) Vita_CardError();
	}
	// Defer reclamation to a later swap if the launcher frame is still in use.
	if (!LoadingThreadDone || Vita_Paused()) return;
	ReleaseLoadingBack();
	if (LoadingBuffer.uid >= 0 && DisplayReleased(LoadingBuffer))
	{
		sceKernelFreeMemBlock(LoadingBuffer.uid);
		LoadingBuffer = DisplayBuffer();
	}
	pending = LoadingBuffer.uid >= 0 || LoadingBack.uid >= 0;
}

bool Vita_RunLauncher(std::vector<std::string> &args, const std::string &lastError, const std::string &message)
{
	Launcher L;
	L.lastError = lastError;
	L.message = message;
	ScanDir(VITA_DATA_DIR, false, L.iwads, L.mods);
	ScanDir(VITA_DATA_DIR "mods/", true, L.iwads, L.mods);
	std::sort(L.iwads.begin(), L.iwads.end(), NameLess);
	std::sort(L.mods.begin(), L.mods.end(), NameLess);
	LoadSelection(L);
	if (L.chosenIwad < 0 && L.iwads.size() == 1) L.chosenIwad = 0;
	if (L.chosenIwad >= 0) L.MoveCursor(0, L.chosenIwad);
	Vita_Log("Launcher: %d IWAD(s), %d mod(s)", (int)L.iwads.size(), (int)L.mods.size());
	fflush(stdout);	// the app may be closed from the launcher; keep what was logged

	VitaSndCache_StartScan();
	LoadFont(L);

	DisplayBuffer bufs[2];
	if (!AllocDisplay(bufs[0]) || !AllocDisplay(bufs[1]))
	{
		// Without a screen to draw on, fall back to the remembered choice.
		Vita_Log("Launcher: could not allocate display buffers");
		for (auto &b : bufs) if (b.uid >= 0) sceKernelFreeMemBlock(b.uid);
		if (!L.CanRun()) return true;	// let the engine pick
		goto build_args;
	}

	{
		sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
		sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);

		SceTouchPanelInfo panel = {};
		if (sceTouchGetPanelInfo(SCE_TOUCH_PORT_FRONT,&panel)<0 || panel.maxDispX<=panel.minDispX || panel.maxDispY<=panel.minDispY)
		{
			panel.minDispX=panel.minDispY=0;
			panel.maxDispX=1919;
			panel.maxDispY=1087;
		}
		int back = 0;
		bool verifyDisplay = false;
		int displayRetries = 0;
		unsigned displayGeneration = Vita_ResumeGeneration();
		unsigned int prevButtons = ~0u;	// ignore buttons held while the app starts
		unsigned int repeatButton = 0;
		int repeatTimer = 0;
		bool touching = false, dragging = false;
		int touchStartY = 0, touchStartScroll = 0, touchList = -1;
		int touchHit = HIT_NONE, touchIndex = -1, touchHitList = -1;
		int lastX = 0, lastY = 0;
		bool run = false, quit = false;

		while (!run && !quit)
		{
			if (Vita_Paused()) { sceKernelDelayThread(50000); continue; }
			if (displayGeneration != Vita_ResumeGeneration())
			{
				displayGeneration = Vita_ResumeGeneration();
				verifyDisplay = true;
				displayRetries = 0;
			}
			if (verifyDisplay && !DisplayReleased(bufs[back]))
			{
				if (DisplayReleased(bufs[back ^ 1])) back ^= 1;
				else
				{
					// If neither buffer can safely be drawn into after a resume,
					// leave the launcher without touching the display or card.
					if (++displayRetries >= 200) return false;
					sceKernelDelayThread(10000);
					continue;
				}
			}
			displayRetries = 0;
			// --- buttons ---
			SceCtrlData pad = {};
			sceCtrlPeekBufferPositive(0, &pad, 1);
			unsigned int buttons = pad.buttons;
			// Left stick works like the D-pad.
			if (pad.ly < 50) buttons |= SCE_CTRL_UP;
			if (pad.ly > 205) buttons |= SCE_CTRL_DOWN;
			if (pad.lx < 50) buttons |= SCE_CTRL_LEFT;
			if (pad.lx > 205) buttons |= SCE_CTRL_RIGHT;
			unsigned int pressed = buttons & ~prevButtons;
			prevButtons = buttons;

			// Auto-repeat for holding up/down (and more on the keyboard).
			const unsigned int repeatable = L.editing
				? (SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT | SCE_CTRL_SQUARE)
				: (SCE_CTRL_UP | SCE_CTRL_DOWN);
			if (pressed & repeatable)
			{
				repeatButton = pressed & repeatable;
				repeatTimer = 18;
			}
			else if (buttons & repeatButton)
			{
				if (--repeatTimer <= 0)
				{
					pressed |= buttons & repeatButton;
					repeatTimer = 4;
				}
			}
			else repeatButton = 0;

			if (L.settings)
			{
				if (pressed & SCE_CTRL_UP) { L.setCursor = (L.setCursor + SET_COUNT - 1) % SET_COUNT; L.deleteArmed = false; }
				if (pressed & SCE_CTRL_DOWN) { L.setCursor = (L.setCursor + 1) % SET_COUNT; L.deleteArmed = false; }
				if (pressed & SCE_CTRL_CROSS)
				{
					int r = ActivateSetting(L, L.setCursor);
					if (r == 1) run = true;
					if (r == 2) quit = true;
				}
				if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_SELECT)) L.settings = false;
			}
			else if (L.editing)
			{
				if (pressed & SCE_CTRL_UP) L.MoveKey(0, -1);
				if (pressed & SCE_CTRL_DOWN) L.MoveKey(0, +1);
				if (pressed & SCE_CTRL_LEFT) L.MoveKey(-1, 0);
				if (pressed & SCE_CTRL_RIGHT) L.MoveKey(+1, 0);
				if (pressed & SCE_CTRL_CROSS) L.PressKey(L.keyCursor);
				if ((pressed & SCE_CTRL_SQUARE) && !L.extraArgs.empty()) L.extraArgs.pop_back();
				if (pressed & SCE_CTRL_TRIANGLE) L.Insert(" ");
				if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_START)) L.editing = false;
			}
			else
			{
				if (pressed & SCE_CTRL_UP) L.Navigate(0,-1);
				else if (pressed & SCE_CTRL_DOWN) L.Navigate(0,1);
				else if (pressed & SCE_CTRL_LEFT) L.Navigate(-1,0);
				else if (pressed & SCE_CTRL_RIGHT) L.Navigate(1,0);
				if (pressed & SCE_CTRL_LTRIGGER) L.Focus(F_GAME);
				if (pressed & SCE_CTRL_RTRIGGER) L.Focus(F_MODS);
				if (pressed & SCE_CTRL_CROSS) run = L.Select();
				if (pressed & SCE_CTRL_SQUARE) L.chosenMods.clear();
				if (pressed & SCE_CTRL_CIRCLE) L.editing = true;
				else if ((pressed & SCE_CTRL_START) && L.CanRun()) run = true;
				if (pressed & SCE_CTRL_SELECT) L.OpenSettings();
			}

			// --- touch: tap selects (on release), drag scrolls ---
			SceTouchData touch = {};
			int samples = sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1);
			if (samples<=0) {} // no sample is not a release
			else if (touch.reportNum > 1) { dragging = touching = true; touchList = -1; }
			else if (touch.reportNum > 0)
			{
				int tx = (int(touch.report[0].x)-panel.minDispX)*SCR_W/(panel.maxDispX-panel.minDispX+1);
				int ty = (int(touch.report[0].y)-panel.minDispY)*SCR_H/(panel.maxDispY-panel.minDispY+1);
				if (!touching)
				{
					touching = true;
					dragging = false;
					touchStartY = ty;
					touchHit = HitTest(L, tx, ty, touchHitList, touchIndex);
					touchList = (touchHit == HIT_ROW || touchHit == HIT_PANEL) ? touchHitList : -1;
					touchStartScroll = touchList >= 0 ? L.list[touchList].scroll : 0;
				}
				else if (touchList >= 0)
				{
					int dy = ty - touchStartY;
					if (abs(dy) > 12) dragging = true;
					if (dragging)
					{
						L.list[touchList].scroll = touchStartScroll - dy / ROW_H;
						L.ClampScroll(touchList);
						auto &ls = L.list[touchList];
						ls.cursor = std::max(ls.scroll, std::min(ls.cursor, ls.scroll+VISIBLE_ROWS-1));
						L.Focus(touchList);
					}
				}
				lastX = tx;
				lastY = ty;
			}
			else if (touching)
			{
				touching = false;
				if (!dragging)
				{
					int l = -1, i = -1;
					int hit = HitTest(L, lastX, lastY, l, i);
					if (hit == HIT_SETROW && touchHit == HIT_SETROW && i == touchIndex)
					{
						if (L.setCursor != i) L.deleteArmed = false;
						L.setCursor = i;
						int r = ActivateSetting(L, i);
						if (r == 1) run = true;
						if (r == 2) quit = true;
					}
					else if (L.settings) {}
					else if (hit == HIT_KEY && touchHit == HIT_KEY && i == touchIndex)
					{
						L.keyCursor = i;
						L.PressKey(i);
					}
					else if (L.editing) {}
					else if (hit == touchHit && (hit==HIT_ARGS || hit==HIT_SETTINGS || hit==HIT_RUN || hit==HIT_CLEAR))
					{
						L.Focus(hit==HIT_ARGS ? F_ARGS : hit==HIT_SETTINGS ? F_SETTINGS : hit==HIT_CLEAR ? F_CLEAR : F_RUN);
						run = L.Select();
					}
					else if (hit == HIT_ROW && touchHit == HIT_ROW && l == touchHitList && i == touchIndex)
					{
						L.list[l].cursor = i;
						L.Focus(l);
						L.Select();
					}
					else if (hit == HIT_PANEL && touchHit==HIT_PANEL && l==touchHitList) L.Focus(l);
				}
			}

			if (L.settings && !L.cacheKnown) L.cacheKnown = VitaSndCache_PeekStats(L.cacheSounds,L.cacheBytes);
			fb = bufs[back].base;
			if (run) DrawLoading(L);
			else if (L.settings) DrawSettings(L);
			else if (L.editing) DrawKeyboard(L);
			else DrawLauncher(L);
			if (run) Vita_SetStartup(true);
			verifyDisplay = !PresentLauncher(bufs[back]);
			if (verifyDisplay) sceKernelDelayThread(10000);
			back ^= 1;
		}

		if (quit)
		{
			SaveSelection(L);	// keep settings changed before quitting
			// Leave the screen black while the app shuts down.
			if (!DisplayReleased(bufs[back])) return false;
			fb = bufs[back].base;
			FillRect(0, 0, SCR_W, SCR_H, RGB(0, 0, 0));
			PresentLauncher(bufs[back]);
			return false;
		}

		// Keep both launcher buffers until the handoff to vitaGL. Draw the
		// same background once on the hidden buffer, then update only the strip.
		LoadingBuffer = bufs[back ^ 1];
		LoadingBack = bufs[back];
		if (DisplayReleased(LoadingBack))
		{
			fb = LoadingBack.base;
			DrawLoading(L);
		}
		else HandOff = true; // keep the static screen until vitaGL takes over
		SaveSelection(L);
	}

build_args:
	if (L.chosenIwad >= 0)
	{
		args.push_back("-iwad");
		args.push_back(L.iwads[L.chosenIwad].path);
	}
	bool fileFlag = false;
	for (int i : L.chosenMods)
	{
		if (L.mods[i].deh) continue;
		if (!fileFlag) { args.push_back("-file"); fileFlag = true; }
		args.push_back(L.mods[i].path);
	}
	for (int i : L.chosenMods)
	{
		if (!L.mods[i].deh) continue;
		args.push_back("-deh");
		args.push_back(L.mods[i].path);
	}

	const size_t gameArgs = args.size();
	// Last, so they can override anything above.
	for (auto &a : SplitArgs(L.extraArgs)) args.push_back(a);
	if (L.build) args.push_back("-vitabuildcache");

	std::string line = "Launcher:";
	for (auto &a : args) line += " " + a;
	Vita_Log("%s", line.c_str());

	if (LoadingBuffer.uid >= 0)
	{
		// Loading times are remembered per game + mod combination.
		uint64_t key = 1469598103934665603ull;
		for (size_t i=0; i<gameArgs; ++i)
		{
			const auto &a = args[i];
			for (unsigned char c : a) { key ^= c; key *= 1099511628211ull; }
			key ^= 0xFF; key *= 1099511628211ull;
		}
		StartLoadingProgress(key, L.build);
	}
	return true;
}
