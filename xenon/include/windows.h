#pragma once
// Xbox 360: the XDK has no windows.h; its Win32 subset comes with xtl.h.
// This directory is first on reVC.vcxproj's include path, so sources need no #ifdef.
// NOD3D and NONET keep d3d9.h and the network headers out: game code does not render through
// D3D directly, and d3d9.h's D3DFMT_* macros collide with librw's own enum in rwd3d.h.
#ifndef NOD3D
#define NOD3D
#endif
#ifndef NONET
#define NONET
#endif
#include <xtl.h>
#include <stdio.h>

// Win32 calls and constants the game uses that the XDK leaves out.
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define LOCALE_USER_DEFAULT 0
#define DATE_SHORTDATE 0
static __inline int GetDateFormat(DWORD locale, DWORD flags, const SYSTEMTIME *date, const char *format, char *out, int size)
{
	(void)locale; (void)flags; (void)format;
	return _snprintf(out, size, "%02d/%02d/%04d", date->wDay, date->wMonth, date->wYear);
}

// A relative path does not open on the console. The Win32 file calls the game makes resolve
// against the current directory skel/xenon/xenon.cpp keeps (see xenon_crt.h), as fopen does.
static __inline HANDLE XenonCreateFile(const char *name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security,
	DWORD disposition, DWORD flags, HANDLE templateFile)
{
	char buf[512];
	return CreateFileA(xenon_resolve_path(name, buf, sizeof(buf)), access, share, security, disposition, flags, templateFile);
}
static __inline HANDLE XenonFindFirstFile(const char *name, WIN32_FIND_DATA *data)
{
	char buf[512];
	return FindFirstFileA(xenon_resolve_path(name, buf, sizeof(buf)), data);
}
static __inline BOOL XenonDeleteFile(const char *name)
{
	char buf[512];
	return DeleteFileA(xenon_resolve_path(name, buf, sizeof(buf)));
}
#undef CreateFile
#define CreateFile XenonCreateFile
#undef FindFirstFile
#define FindFirstFile XenonFindFirstFile
#undef DeleteFile
#define DeleteFile XenonDeleteFile
