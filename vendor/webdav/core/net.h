#pragma once
// TCP for the server core: src/host/net_posix.cpp, src/xbox/net_xbox.cpp. A socket is an int handle.

enum { NET_CLOSED = 0, NET_ERROR = -1, NET_TIMEOUT = -2 };

int net_listen(int port);	// -1 on failure (logged)
int net_accept(int listener, char *peer, int peerSize);	// blocks; -1 on failure; peer: "a.b.c.d"
// Up to size bytes: > 0 read, NET_CLOSED, NET_ERROR, or NET_TIMEOUT after timeoutMs without data.
int net_recv(int s, char *buf, int size, int timeoutMs);
bool net_send(int s, const char *buf, int size);	// all of it, or false
void net_close(int s);
