#pragma once
// What the server core needs from the platform: threads, a lock, clocks, a log line. Implemented by
// src/host/sys_posix.cpp (the Linux test build) and src/xbox/sys_xbox.cpp (the console).

#include <stdio.h>
#include <stdarg.h>

// VS2010 has no C99 snprintf, and its _snprintf leaves a full buffer unterminated.
#if defined(_MSC_VER) && _MSC_VER < 1900
static inline int
c99_snprintf(char *buf, size_t size, const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	int n = _vsnprintf(buf, size, fmt, args);
	va_end(args);
	if(size > 0)
		buf[size - 1] = '\0';
	return n < 0 ? (int)size : n;
}
#define snprintf c99_snprintf
#include <stdlib.h>
#define strtoull _strtoui64
#endif

typedef long long s64;
typedef unsigned long long u64;

struct Mutex;
Mutex *mutex_new(void);
void mutex_lock(Mutex *m);
void mutex_unlock(Mutex *m);

// A signal one thread waits for and another gives; each wait takes one signal (auto-reset).
struct Event;
Event *event_new(void);
void event_free(Event *e);
void event_set(Event *e);
void event_wait(Event *e);

// Starts fn(arg) on a new thread; false when the platform refuses.
bool thread_start(void (*fn)(void *), void *arg);

double time_seconds(void);	// monotonic, for speeds and timeouts
s64 time_unix(void);	// UTC seconds since 1970, for HTTP dates
void sleep_ms(int ms);

void log_line(const char *fmt, ...);	// one line; the newline is added

// Held for its scope.
struct Locked {
	Mutex *m;
	explicit Locked(Mutex *mutex) : m(mutex) { mutex_lock(m); }
	~Locked() { mutex_unlock(m); }
};
