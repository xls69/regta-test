#pragma once
#include "sys.h"
#include "events.h"

// The WebDAV server: a listener thread and a thread per connection (at most SERVER_MAX_CONNS).
// The status screen reads what it is doing through server_status and server_events.

enum { SERVER_MAX_CONNS = 16, SERVER_EVENTS = 8 };

bool server_start(int port);	// false when the port cannot be opened (logged)

struct ConnStatus {
	bool active;
	char peer[24];
	char method[12];
	char path[96];	// what it is working on, shortened
	u64 done, total;	// bytes of the body in flight (total 0: unknown)
	double started;	// time_seconds() of the request
};
struct ServerStatus {
	ConnStatus conns[SERVER_MAX_CONNS];
	u64 bytesIn, bytesOut;	// since start
	unsigned requests;
};
void server_status(ServerStatus *out);

// For the request handlers: what a connection is doing, and traffic counts.
void server_progress(int slot, const char *method, const char *path, u64 done, u64 total);
void server_traffic(u64 in, u64 out);
