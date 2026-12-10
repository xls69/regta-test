// The webdav server inside reVC: the glue, and nothing else.
//
// Why it is here at all: reVC on the console had no way to be looked at while it ran. Aurora's
// FTP answers only between games, so reading reVC.log meant asking the owner to quit, and
// replacing the xex meant asking them to launch it again - six minutes a round, and every round
// needed a person. With the server in, a round is seconds and needs nobody:
//
//   curl --anyauth -u xbox:xbox -T default.xex http://127.0.0.1:18080/Hdd1/Freeboot/reVC/default.xex
//   curl --anyauth -u xbox:xbox -X POST       http://127.0.0.1:18080/_webdav/restart
//   curl --anyauth -u xbox:xbox               http://127.0.0.1:18080/Hdd1/Freeboot/reVC/reVC.log
//
// The server is webdav-xenon (private repo `webdav-xenon.git`), carried over unchanged in
// vendor/webdav/core and vendor/webdav/xbox - about 3600 lines of C++03 with no engine ties,
// already proven on this console. Only platform.h is ours (see the note there).
//
// RELEASE ONLY. Everything in this file is inside #ifndef MASTER, so the build that gets handed
// out has no listening socket, no extra threads and none of the code. A file server in a shipped
// game would be a security hole, not a feature.

#ifndef MASTER

// By path, not by name: the port has its own src/skel/platform.h earlier on the include path.
#include "xbox/platform.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include "core/server.h"
#include "core/auth.h"
#include "core/dav.h"

void net_startup(void);                 // xbox/net_xbox.cpp
void fs_xbox_init(bool writeSystem);    // xbox/fs_xbox.cpp

// The port's own log sink. xenon_log is already declared for every source file (xenon_crt.h is
// force-included project-wide, with C linkage). The flush itself is static in
// src/skel/xenon/xenon.cpp, so that file exposes xenon_log_commit for callers outside it.
// Either way the server's lines land in game:\reVC.log in the same order as the game's own,
// which is the point - "did that upload land before or after the hitch" is answered by the order.
void xenon_log_commit(void);

void
xlog(const char *fmt, ...)
{
	char line[1024];
	va_list args;
	va_start(args, fmt);
	_vsnprintf(line, sizeof(line) - 1, fmt, args);
	va_end(args);
	line[sizeof(line) - 1] = '\0';
	xenon_log(line);
}

void
xlog_flush(void)
{
	// The port flushes from its writer thread; a caller that wants its line on the disk before
	// something drastic happens (the restart below) goes through this.
	xenon_log_commit();
}

double
plat_seconds(void)
{
	static LARGE_INTEGER frequency;
	static bool have_frequency = false;
	if(!have_frequency){
		QueryPerformanceFrequency(&frequency);
		have_frequency = true;
	}
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return frequency.QuadPart ? (double)now.QuadPart / (double)frequency.QuadPart : 0.0;
}

// POST /_webdav/restart. The response has to get out before the image goes, hence the short
// sleep; the console allows a running xex to be overwritten, so the new one is already on the
// drive by the time this runs.
static void
webdav_restart(void)
{
	xlog("[webdav] restart: launching game:\\default.xex again\n");
	xlog_flush();
	Sleep(200);
	XLaunchNewImage("game:\\default.xex", 0);
}

// Called once from the platform layer's start-up, after the log exists and before the game
// starts streaming. Failure is logged and ignored: a dev build that cannot open port 80 still
// has to run.
void
revc_webdav_start(void)
{
	static bool started = false;
	if(started)
		return;
	started = true;

	net_startup();
	// false: the system partitions stay read-only. The owner's rule, and the only thing on the
	// drive this build has any business writing is its own directory.
	fs_xbox_init(false);
	auth_init();
	auth_set("xbox", "xbox");
	// Read anywhere, write only here. The login above is a constant in the source, so without
	// this anything on the LAN could delete another title's files on Hdd1.
	dav_write_root = "Hdd1/Freeboot/reVC";
	dav_restart_hook = webdav_restart;

	if(server_start(80))
		xlog("[webdav] serving on port 80 (Release build only)\n");
	else
		xlog("[webdav] could not open port 80 - carrying on without it\n");
}

#endif // MASTER
