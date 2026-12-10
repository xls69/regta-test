// sys.h on the console: Win32 threads spread over the hardware threads, the log in platform.cpp.
#include "platform.h"
#include "sys.h"

struct Mutex {
	CRITICAL_SECTION cs;
};

Mutex *
mutex_new(void)
{
	Mutex *m = new Mutex;
	InitializeCriticalSection(&m->cs);
	return m;
}

void mutex_lock(Mutex *m) { EnterCriticalSection(&m->cs); }
void mutex_unlock(Mutex *m) { LeaveCriticalSection(&m->cs); }

struct Event {
	HANDLE h;
};

Event *
event_new(void)
{
	Event *e = new Event;
	e->h = CreateEvent(NULL, FALSE, FALSE, NULL);	// auto-reset
	return e;
}

void
event_free(Event *e)
{
	CloseHandle(e->h);
	delete e;
}

void event_set(Event *e) { SetEvent(e->h); }
void event_wait(Event *e) { WaitForSingleObject(e->h, INFINITE); }

struct ThreadStart {
	void (*fn)(void *);
	void *arg;
};

static DWORD WINAPI
thread_main(LPVOID p)
{
	ThreadStart s = *(ThreadStart*)p;
	delete (ThreadStart*)p;
	s.fn(s.arg);
	return 0;
}

// A thread made by CreateThread runs on its creator's hardware thread.
//
// EDIT (reVC): upstream spreads the server's threads round hardware threads 1-5, which is right
// for a standalone file server with the whole console to itself. Inside reVC those are taken:
// the game is on 0, CdStream on 2, the stream threads on 3, the log writer on 4 and XAudio2 on
// 4-5. Only 1 is free, so the server is pinned there - and it has to be, because this build is
// the one performance is measured with and a server thread landing on the audio or streaming
// thread would show up in the numbers as a fault of the game.
bool
thread_start(void (*fn)(void *), void *arg)
{
	ThreadStart *s = new ThreadStart;
	s->fn = fn;
	s->arg = arg;
	HANDLE h = CreateThread(NULL, 256 * 1024, thread_main, s, CREATE_SUSPENDED, NULL);
	if(!h){
		delete s;
		return false;
	}
	XSetThreadProcessor(h, 1);	// EDIT (reVC): see the note above - the one free hardware thread
	ResumeThread(h);
	CloseHandle(h);
	return true;
}

double time_seconds(void) { return plat_seconds(); }

s64
time_unix(void)
{
	FILETIME ft;
	GetSystemTimeAsFileTime(&ft);
	u64 t = (u64)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
	return (s64)(t / 10000000) - 11644473600LL;
}

void sleep_ms(int ms) { Sleep(ms); }

void
log_line(const char *fmt, ...)
{
	char line[1024];
	va_list args;
	va_start(args, fmt);
	_vsnprintf(line, sizeof(line) - 2, fmt, args);
	va_end(args);
	line[sizeof(line) - 2] = '\0';
	strcat(line, "\n");
	xlog("%s", line);
}
