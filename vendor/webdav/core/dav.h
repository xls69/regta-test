#pragma once
#include "http.h"

// Answers one request; false when the connection should close.
bool dav_handle(Conn &c, Request &r);

// Development builds: POST /_webdav/restart (after login) calls this, e.g. to start a freshly
// uploaded build. NULL (the default) turns the request away.
extern void (*dav_restart_hook)(void);

// Where writes are allowed, as a server path without a leading slash ("Hdd1/Freeboot/reVC"), or
// NULL for anywhere. Reads are never restricted.
extern const char *dav_write_root;
