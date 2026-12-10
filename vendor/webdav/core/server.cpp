#include "server.h"
#include "auth.h"
#include "dav.h"
#include "locks.h"
#include "net.h"
#include "util.h"
#include <stdlib.h>
#include <string.h>

static Mutex *statusMutex;
static ServerStatus status;
static ServerEvent events[SERVER_EVENTS];
static int numEvents;

void
server_status(ServerStatus *out)
{
	Locked hold(statusMutex);
	*out = status;
}

int
server_events(ServerEvent *out, int max)
{
	Locked hold(statusMutex);
	int n = numEvents < max ? numEvents : max;
	for(int i = 0; i < n; i++)
		out[i] = events[numEvents - n + i];
	return n;
}

void
server_event(EventKind kind, const char *name, u64 a, u64 b, int err)
{
	ServerEvent e;
	e.kind = kind;
	str_copy(e.name, sizeof(e.name), name);
	e.a = a;
	e.b = b;
	e.err = err;
	e.when = time_unix();
	char line[256];
	event_format(e, event_template_en(kind), fs_error_en(err), line, sizeof(line));
	log_line("event: %s", line);
	Locked hold(statusMutex);
	if(numEvents == SERVER_EVENTS){
		memmove(&events[0], &events[1], sizeof(events[0]) * (SERVER_EVENTS - 1));
		numEvents--;
	}
	events[numEvents++] = e;
}

void
server_progress(int slot, const char *method, const char *path, u64 done, u64 total)
{
	Locked hold(statusMutex);
	ConnStatus &s = status.conns[slot];
	if(strcmp(s.method, method) != 0 || strncmp(s.path, path, sizeof(s.path) - 1) != 0){
		str_copy(s.method, sizeof(s.method), method);
		str_copy(s.path, sizeof(s.path), path);
		s.started = time_seconds();
	}
	s.done = done;
	s.total = total;
}

void
server_traffic(u64 in, u64 out)
{
	Locked hold(statusMutex);
	status.bytesIn += in;
	status.bytesOut += out;
}

struct Start {
	int s;
	int slot;
	char peer[24];
};

static void
connection(void *arg)
{
	Start *start = (Start*)arg;
	Conn *c = (Conn*)malloc(sizeof(Conn));
	// Before anything can go wrong: the clean-up below frees c->io2, and it used to run on a
	// connection that was never zeroed when the 1 MB io buffer was the allocation that failed -
	// free() on whatever the heap happened to hold, in the game's own heap.
	if(c)
		memset(c, 0, sizeof(*c));
	char *io = (char*)malloc(IO_BUF);
	if(c && io){
		c->s = start->s;
		c->slot = start->slot;
		c->io = io;
		str_copy(c->peer, sizeof(c->peer), start->peer);
		Request *r = new Request;
		// Zeroed: http_read_request can refuse a malformed request line before it copies the
		// method in, and the error response then reads r->method.
		memset(r, 0, sizeof(*r));
		for(;;){
			int e = http_read_request(*c, *r);
			if(e == REQ_GONE)
				break;
			{
				Locked hold(statusMutex);
				status.requests++;
			}
			if(e != REQ_OK){
				r->keepAlive = false;
				if(e == 431 || e == 414)
					log_line("%s: request refused (%d)", c->peer, e);
				http_respond_text(*c, *r, e, NULL);
				break;
			}
			log_line("%s: %s %s", c->peer, r->method, r->target);
			if(httpTrace)
				for(int i = 0; i < r->numHeaders; i++)
					log_line("    %s: %s", r->headers[i].name, r->headers[i].value);
			bool again = dav_handle(*c, *r);
			server_progress(c->slot, "", "", 0, 0);	// done: the screen lists work in flight only
			if(!again)
				break;
		}
		delete r;
	}else
		log_line("%s: out of memory for a connection", start->peer);
	net_close(start->s);
	if(c)
		free(c->io2);
	free(io);
	free(c);
	{
		Locked hold(statusMutex);
		memset(&status.conns[start->slot], 0, sizeof(ConnStatus));
	}
	delete start;
}

static int listener;

static void
accept_loop(void *)
{
	for(;;){
		char peer[24];
		int s = net_accept(listener, peer, sizeof(peer));
		if(s < 0){
			sleep_ms(100);
			continue;
		}
		int slot = -1;
		{
			Locked hold(statusMutex);
			for(int i = 0; i < SERVER_MAX_CONNS && slot < 0; i++)
				if(!status.conns[i].active){
					slot = i;
					memset(&status.conns[i], 0, sizeof(ConnStatus));
					status.conns[i].active = true;
					str_copy(status.conns[i].peer, sizeof(status.conns[i].peer), peer);
				}
		}
		if(slot < 0){
			static const char busy[] = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nRetry-After: 2\r\nConnection: close\r\n\r\n";
			net_send(s, busy, sizeof(busy) - 1);
			net_close(s);
			log_line("%s: refused, %d connections already", peer, SERVER_MAX_CONNS);
			continue;
		}
		Start *start = new Start;
		start->s = s;
		start->slot = slot;
		str_copy(start->peer, sizeof(start->peer), peer);
		if(!thread_start(connection, start)){
			net_close(s);
			Locked hold(statusMutex);
			status.conns[slot].active = false;
			delete start;
		}
	}
}

bool
server_start(int port)
{
	statusMutex = mutex_new();
	locks_init();
	listener = net_listen(port);
	if(listener < 0)
		return false;
	if(!thread_start(accept_loop, NULL))
		return false;
	log_line("server: listening on port %d", port);
	return true;
}
