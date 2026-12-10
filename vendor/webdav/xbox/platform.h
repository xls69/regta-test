// What the carried-over webdav server expects of the title around it.
//
// In webdav-xenon this header is the whole platform layer of a standalone app - a crash filter,
// a halt screen, a D3D device, a clock. Inside reVC the title already has all of that, so only
// two things are left: somewhere to log, and a clock. Both are implemented in webdav_xenon.cpp
// on top of the port's own.
//
// Keeping the header's NAME and those two signatures is what lets the server's files
// (core/*, xbox/*) stay byte-identical to the webdav-xenon originals, so re-syncing them later
// is a copy and nothing else.
//
// It lives in xbox/ next to the three files that include it, and that placement is load-bearing:
// the port has its OWN src/skel/platform.h, and src/skel is earlier on the project's include
// path. A quoted include searches the including file's own directory first, so sitting here is
// what makes `#include "platform.h"` in fs_xbox.cpp mean this one - without either editing the
// carried-over files or shadowing the port's header for the rest of the project.

#ifndef REVC_WEBDAV_PLATFORM_H
#define REVC_WEBDAV_PLATFORM_H

#include <xtl.h>

void xlog(const char *fmt, ...);     // a line in game:\reVC.log, through the port's own writer
void xlog_flush(void);
double plat_seconds(void);           // since boot, from the performance counter

#endif // REVC_WEBDAV_PLATFORM_H
