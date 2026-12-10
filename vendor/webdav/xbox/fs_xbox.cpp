// fs.h on the console: the drives are linked into the object namespace ("Hdd1:" -> the hard disk's
// data partition) and then used through Win32 calls. The XDK's CRT file calls (_open, _stat,
// _findfirst) never reach the kernel, so none are used.
//
// FATX names are single bytes. The core speaks UTF-8; bytes over 0x7F in a name on the drive are
// taken as Latin-1, both ways, so any existing file can be listed, read and deleted.
#include "platform.h"
#include "fs.h"
#include "util.h"
#include <string.h>

struct KString {
	USHORT length, maxLength;
	const char *buffer;
};
extern "C" {
VOID RtlInitAnsiString(KString *dst, const char *src);
LONG ObCreateSymbolicLink(KString *link, KString *device);
}

struct Drive {
	const char *name, *device;
	bool system;	// Flash and the system partition: read-only unless the ini says otherwise
};
static const Drive drives[] = {
	{ "Hdd1", "\\Device\\Harddisk0\\Partition1", false },
	{ "Usb0", "\\Device\\Mass0", false },
	{ "Usb1", "\\Device\\Mass1", false },
	{ "Usb2", "\\Device\\Mass2", false },
	{ "Mu0", "\\Device\\Mu0", false },
	{ "Mu1", "\\Device\\Mu1", false },
	{ "Dvd", "\\Device\\Cdrom0", true },	// read-only anyway
	{ "HddX", "\\Device\\Harddisk0\\SystemPartition", true },
	{ "Flash", "\\Device\\Flash", true },
};
enum { NUM_DRIVES = sizeof(drives) / sizeof(drives[0]) };
static bool systemWritable;

void
fs_xbox_init(bool writeSystem)
{
	systemWritable = writeSystem;
	for(int i = 0; i < NUM_DRIVES; i++){
		char link[32];
		snprintf(link, sizeof(link), "\\??\\%s:", drives[i].name);
		KString l, d;
		RtlInitAnsiString(&l, link);
		RtlInitAnsiString(&d, drives[i].device);
		LONG st = ObCreateSymbolicLink(&l, &d);	// 0xC0000035: linked already, by us or a dashboard
		if(st != 0 && st != (LONG)0xC0000035)
			log_line("fs: link %s -> %s: %08lX", link, drives[i].device, st);
	}
	log_line("fs: drives linked, system drives %s", writeSystem ? "WRITABLE" : "read-only");
}

static const Drive *
drive_of(const char *path)
{
	size_t n = strcspn(path, "/");
	for(int i = 0; i < NUM_DRIVES; i++)
		if(strlen(drives[i].name) == n && _strnicmp(drives[i].name, path, n) == 0)
			return &drives[i];
	return NULL;
}

// "Hdd1/Games/x" -> "Hdd1:\Games\x" (the drive alone gets its root, "Hdd1:\"). False when the drive
// is unknown or a character has no single-byte form.
static bool
native(const char *path, char *out, int size)
{
	const Drive *d = drive_of(path);
	if(!d)
		return false;
	int n = snprintf(out, size, "%s:\\", d->name);
	const unsigned char *p = (const unsigned char*)path + strlen(d->name);
	if(*p == '/')
		p++;
	while(*p && n < size - 1){
		unsigned c = *p++;
		if(c >= 0xC0 && c < 0xE0 && (*p & 0xC0) == 0x80){	// two-byte UTF-8: U+0080..U+07FF
			c = (c & 0x1F) << 6 | (*p++ & 0x3F);
			if(c > 0xFF)
				return false;
		}else if(c >= 0x80)
			return false;
		out[n++] = c == '/' ? '\\' : (char)c;
	}
	if(*p)
		return false;
	out[n] = '\0';
	return true;
}

static void
to_utf8(const char *name, char *out, int size)
{
	int n = 0;
	for(const unsigned char *p = (const unsigned char*)name; *p && n < size - 2; p++)
		if(*p < 0x80)
			out[n++] = (char)*p;
		else{
			out[n++] = (char)(0xC0 | *p >> 6);
			out[n++] = (char)(0x80 | (*p & 0x3F));
		}
	out[n] = '\0';
}

static FsResult
from_error(DWORD e)
{
	switch(e){
	case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_NOT_READY: return FS_NOT_FOUND;
	case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS: return FS_EXISTS;
	case ERROR_ACCESS_DENIED: case ERROR_WRITE_PROTECT: case ERROR_SHARING_VIOLATION: return FS_DENIED;
	case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return FS_FULL;
	case ERROR_DIR_NOT_EMPTY: return FS_NOT_EMPTY;
	case ERROR_INVALID_NAME: case ERROR_FILENAME_EXCED_RANGE: case ERROR_BAD_PATHNAME: return FS_BAD_NAME;
	default: return FS_IO;
	}
}

static FsResult
last_error(void)
{
	return from_error(GetLastError());
}

static s64
unix_time(const FILETIME &ft)
{
	u64 t = (u64)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
	return t ? (s64)(t / 10000000) - 11644473600LL : 0;
}

int
fs_drives(FsDrive *out, int max)
{
	int n = 0;
	for(int i = 0; i < NUM_DRIVES && n < max; i++){
		char root[16];
		snprintf(root, sizeof(root), "%s:\\", drives[i].name);
		ULARGE_INTEGER freeBytes, total;
		if(!GetDiskFreeSpaceExA(root, &freeBytes, &total, NULL))	// absent: no stick in the port
			continue;
		str_copy(out[n].name, sizeof(out[n].name), drives[i].name);
		out[n].writable = fs_drive_writable(drives[i].name);
		n++;
	}
	return n;
}

bool
fs_drive_writable(const char *path)
{
	const Drive *d = drive_of(path);
	return d && strcmp(d->name, "Dvd") != 0 && (!d->system || systemWritable);
}

FsResult
fs_stat(const char *path, FsStat *st)
{
	char n[512];
	if(!native(path, n, sizeof(n)))
		return FS_NOT_FOUND;
	if(!strchr(path, '/')){	// a drive's root has no attributes of its own
		ULARGE_INTEGER freeBytes, total;
		if(!GetDiskFreeSpaceExA(n, &freeBytes, &total, NULL))
			return FS_NOT_FOUND;
		st->isDir = true;
		st->size = 0;
		st->mtime = st->ctime = time_unix();
		return FS_OK;
	}
	WIN32_FILE_ATTRIBUTE_DATA a;
	if(!GetFileAttributesExA(n, GetFileExInfoStandard, &a))
		return last_error();
	st->isDir = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
	st->size = st->isDir ? 0 : (u64)a.nFileSizeHigh << 32 | a.nFileSizeLow;
	st->mtime = unix_time(a.ftLastWriteTime);
	st->ctime = unix_time(a.ftCreationTime);
	if(!st->ctime)
		st->ctime = st->mtime;
	return FS_OK;
}

bool
fs_space(const char *path, u64 *freeBytes, u64 *totalBytes)
{
	char root[16];
	const Drive *d = drive_of(path);
	if(!d)
		return false;
	snprintf(root, sizeof(root), "%s:\\", d->name);
	ULARGE_INTEGER f, t;
	if(!GetDiskFreeSpaceExA(root, &f, &t, NULL))
		return false;
	*freeBytes = f.QuadPart;
	*totalBytes = t.QuadPart;
	return true;
}

struct FsDir {
	HANDLE h;
	WIN32_FIND_DATAA fd;
	bool pending;	// fd holds an entry not handed out yet
};

FsResult
fs_opendir(const char *path, FsDir **dir)
{
	char n[512];
	if(!native(path, n, sizeof(n) - 2))
		return FS_NOT_FOUND;
	size_t len = strlen(n);
	strcpy(n + len, n[len - 1] == '\\' ? "*" : "\\*");
	FsDir *d = new FsDir;
	d->h = FindFirstFileA(n, &d->fd);
	if(d->h == INVALID_HANDLE_VALUE){
		DWORD e = GetLastError();
		delete d;
		if(e == ERROR_FILE_NOT_FOUND || e == ERROR_NO_MORE_FILES){	// an empty folder
			*dir = new FsDir;
			(*dir)->h = INVALID_HANDLE_VALUE;
			(*dir)->pending = false;
			return FS_OK;
		}
		return from_error(e);
	}
	d->pending = true;
	*dir = d;
	return FS_OK;
}

bool
fs_readdir(FsDir *d, char *name, int nameSize, FsStat *st)
{
	for(;;){
		if(!d->pending){
			if(d->h == INVALID_HANDLE_VALUE || !FindNextFileA(d->h, &d->fd))
				return false;
		}
		d->pending = false;
		const char *n = d->fd.cFileName;
		if(strcmp(n, ".") == 0 || strcmp(n, "..") == 0)
			continue;
		to_utf8(n, name, nameSize);
		st->isDir = (d->fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
		st->size = st->isDir ? 0 : (u64)d->fd.nFileSizeHigh << 32 | d->fd.nFileSizeLow;
		st->mtime = unix_time(d->fd.ftLastWriteTime);
		st->ctime = unix_time(d->fd.ftCreationTime);
		if(!st->ctime)
			st->ctime = st->mtime;
		return true;
	}
}

void
fs_closedir(FsDir *d)
{
	if(d->h != INVALID_HANDLE_VALUE)
		FindClose(d->h);
	delete d;
}

struct FsFile {
	HANDLE h;
};

static FsResult
open_file(const char *path, bool write, FsFile **f)
{
	char n[512];
	if(!native(path, n, sizeof(n)))
		return write ? FS_BAD_NAME : FS_NOT_FOUND;
	if(write && !fs_drive_writable(path))
		return FS_DENIED;
	// A reader lets writers be: a file another handle writes (a log) can still be downloaded.
	HANDLE h = CreateFileA(n, write ? GENERIC_WRITE : GENERIC_READ, write ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
		write ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
	if(h == INVALID_HANDLE_VALUE)
		return last_error();
	*f = new FsFile;
	(*f)->h = h;
	return FS_OK;
}

FsResult fs_open_read(const char *path, FsFile **f) { return open_file(path, false, f); }
FsResult fs_create(const char *path, FsFile **f) { return open_file(path, true, f); }

int
fs_read(FsFile *f, char *buf, int size)
{
	DWORD got;
	if(!ReadFile(f->h, buf, size, &got, NULL))
		return -1;
	return (int)got;
}

FsResult
fs_write(FsFile *f, const char *buf, int size)
{
	DWORD done;
	if(!WriteFile(f->h, buf, size, &done, NULL))
		return last_error();
	return done == (DWORD)size ? FS_OK : FS_FULL;
}

bool
fs_seek(FsFile *f, u64 offset)
{
	LARGE_INTEGER to;
	to.QuadPart = (LONGLONG)offset;
	return SetFilePointerEx(f->h, to, NULL, FILE_BEGIN) != 0;
}

FsResult
fs_close(FsFile *f)
{
	FsResult r = CloseHandle(f->h) ? FS_OK : last_error();
	delete f;
	return r;
}

// A change: the path in native form, or the reason it cannot be.
static FsResult
writable_native(const char *path, char *n, int size)
{
	if(!native(path, n, size))
		return FS_BAD_NAME;
	return fs_drive_writable(path) ? FS_OK : FS_DENIED;
}

FsResult
fs_mkdir(const char *path)
{
	char n[512];
	FsResult r = writable_native(path, n, sizeof(n));
	if(r != FS_OK)
		return r;
	return CreateDirectoryA(n, NULL) ? FS_OK : last_error();
}

FsResult
fs_remove(const char *path)
{
	char n[512];
	FsResult r = writable_native(path, n, sizeof(n));
	if(r != FS_OK)
		return r;
	return DeleteFileA(n) ? FS_OK : last_error();
}

FsResult
fs_rmdir(const char *path)
{
	char n[512];
	FsResult r = writable_native(path, n, sizeof(n));
	if(r != FS_OK)
		return r;
	return RemoveDirectoryA(n) ? FS_OK : last_error();
}

FsResult
fs_rename(const char *from, const char *to)
{
	char a[512], b[512];
	FsResult r = writable_native(from, a, sizeof(a));
	if(r == FS_OK)
		r = writable_native(to, b, sizeof(b));
	if(r != FS_OK)
		return r;
	if(drive_of(from) != drive_of(to))
		return FS_IO;	// another drive: the core copies
	if(GetFileAttributesA(b) != (DWORD)-1)	// INVALID_FILE_ATTRIBUTES, which the XDK lacks
		return FS_EXISTS;
	return MoveFileA(a, b) ? FS_OK : last_error();
}

FsResult
fs_set_mtime(const char *path, s64 mtime)
{
	char n[512];
	FsResult r = writable_native(path, n, sizeof(n));
	if(r != FS_OK)
		return r;
	HANDLE h = CreateFileA(n, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if(h == INVALID_HANDLE_VALUE)
		return last_error();
	u64 t = (u64)(mtime + 11644473600LL) * 10000000;
	FILETIME ft;
	ft.dwLowDateTime = (DWORD)t;
	ft.dwHighDateTime = (DWORD)(t >> 32);
	BOOL ok = SetFileTime(h, NULL, NULL, &ft);
	CloseHandle(h);
	return ok ? FS_OK : last_error();
}
