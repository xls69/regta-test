#pragma once
#include "sys.h"
// The console's drives for the server core: src/host/fs_posix.cpp (directories standing in for drives),
// src/xbox/fs_xbox.cpp (Hdd1:, Usb0: ...). Paths are UTF-8, '/'-separated, relative to the server root:
// "Hdd1/Games/Halo 3/default.xex". The first component names a drive; "" is the root, which lists them.

enum FsResult {
	FS_OK,
	FS_NOT_FOUND,	// the path or a parent of it does not exist
	FS_EXISTS,
	FS_DENIED,	// read-only drive, or the system refused
	FS_FULL,
	FS_NOT_EMPTY,
	FS_BAD_NAME,	// the drive cannot hold this name
	FS_IO,
};

struct FsStat {
	bool isDir;
	u64 size;
	s64 mtime, ctime;	// UTC seconds since 1970
};

struct FsDrive {
	char name[16];
	bool writable;
};
int fs_drives(FsDrive *out, int max);	// the drives present now
bool fs_drive_writable(const char *path);	// false for the root and read-only drives

FsResult fs_stat(const char *path, FsStat *st);
bool fs_space(const char *path, u64 *freeBytes, u64 *totalBytes);	// of the path's drive

struct FsDir;
FsResult fs_opendir(const char *path, FsDir **dir);
bool fs_readdir(FsDir *dir, char *name, int nameSize, FsStat *st);	// false at the end
void fs_closedir(FsDir *dir);

struct FsFile;
FsResult fs_open_read(const char *path, FsFile **f);
FsResult fs_create(const char *path, FsFile **f);	// new or truncated
int fs_read(FsFile *f, char *buf, int size);	// bytes read, 0 at the end, -1 on error
FsResult fs_write(FsFile *f, const char *buf, int size);
bool fs_seek(FsFile *f, u64 offset);
FsResult fs_close(FsFile *f);	// a failed flush of the last writes shows here

FsResult fs_mkdir(const char *path);
FsResult fs_remove(const char *path);	// a file
FsResult fs_rmdir(const char *path);	// an empty directory
FsResult fs_rename(const char *from, const char *to);	// fails with FS_EXISTS when `to` exists
FsResult fs_set_mtime(const char *path, s64 mtime);
