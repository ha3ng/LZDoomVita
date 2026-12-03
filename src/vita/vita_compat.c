/*
** vita_compat.c
** [Vita] POSIX functions newlib declares but the Vita does not provide.
**
** This file is part of the Vita port of LZDoom and is distributed under the
** same license as the rest of the program (GPLv3).
*/

#include <stdio.h>
#include <stddef.h>
#include <ctype.h>
#include <errno.h>
#include <fnmatch.h>
#include <pwd.h>

// No user database: NicePath() then expands paths through $HOME alone.
struct passwd *getpwuid(uid_t uid) { (void)uid; return NULL; }
struct passwd *getpwnam(const char *name) { (void)name; return NULL; }

// No processes to spawn (the Linux build uses these for kdialog/zenity).
FILE *popen(const char *command, const char *mode)
{
	(void)command; (void)mode;
	errno = ENOSYS;
	return NULL;
}

int pclose(FILE *stream) { (void)stream; return -1; }

// Wildcard matching for I_FindFirst: '*', '?' and '[...]' classes.
// The Vita file system is case-insensitive, so matching is too.
static int match_class(const char **pp, int c, int flags)
{
	const char *p = *pp + 1; // past '['
	int negate = 0, matched = 0;
	if (*p == '!' || *p == '^') { negate = 1; p++; }
	if (*p == ']') { matched = (c == ']'); p++; }
	while (*p && *p != ']')
	{
		int lo = (unsigned char)*p, hi;
		if (lo == '\\' && !(flags & FNM_NOESCAPE) && p[1]) lo = (unsigned char)*++p;
		hi = lo;
		if (p[1] == '-' && p[2] && p[2] != ']')
		{
			hi = (unsigned char)p[2];
			p += 2;
		}
		if (tolower(c) >= tolower(lo) && tolower(c) <= tolower(hi)) matched = 1;
		p++;
	}
	if (*p != ']') return -1; // malformed: treat '[' literally
	*pp = p + 1;
	return matched != negate;
}

int fnmatch(const char *pattern, const char *string, int flags)
{
	const char *p = pattern, *s = string;
	const char *star_p = NULL, *star_s = NULL;

	while (*s)
	{
		if (*p == '*')
		{
			while (*p == '*') p++;
			if (*p == '\0') return 0;
			star_p = p;
			star_s = s;
			continue;
		}
		if (*p == '?')
		{
			p++; s++;
			continue;
		}
		if (*p == '[')
		{
			const char *q = p;
			int r = match_class(&q, (unsigned char)*s, flags);
			if (r == 1) { p = q; s++; continue; }
			if (r == -1 && *s == '[') { p++; s++; continue; }
		}
		else
		{
			int pc = (unsigned char)*p;
			if (pc == '\\' && !(flags & FNM_NOESCAPE) && p[1]) pc = (unsigned char)*++p;
			if (pc != '\0' && tolower(pc) == tolower((unsigned char)*s))
			{
				p++; s++;
				continue;
			}
		}
		// Mismatch: let the last '*' absorb one more character.
		if (star_p == NULL) return FNM_NOMATCH;
		p = star_p;
		s = ++star_s;
	}
	while (*p == '*') p++;
	return *p == '\0' ? 0 : FNM_NOMATCH;
}
