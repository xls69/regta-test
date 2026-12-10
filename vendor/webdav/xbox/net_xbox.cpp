// net.h on the console. A retail console takes TCP connections from the LAN only on sockets marked
// with the undocumented options 0x5801 and 0x5802: the stage 1 probe on the owner's console (2026-09-23)
// reached those, and neither the XDK's XNET_STARTUP_BYPASS_SECURITY (devkits only) nor the SYSAPP
// caller alone.
// EDIT (reVC): the socket API, asked for by name. In webdav-xenon <xtl.h> brought it along, but
// inside reVC the include path puts xenon/include/windows.h first and that stub defines NONET
// before pulling xtl.h - which is right for the game (d3d9.h's D3DFMT_* macros collide with
// librw's enum, and game code has no business opening sockets) and leaves this one file without
// winsock. winsockx.h is the XDK's own header for it and does not care about NONET.
#include <winsockx.h>

#include "platform.h"
#include "net.h"
#include "sys.h"
#include <string.h>

enum { SO_INSECURE_A = 0x5801, SO_INSECURE_B = 0x5802 };

void
net_startup(void)
{
	XNetStartupParams p;
	ZeroMemory(&p, sizeof(p));
	p.cfgSizeOfStruct = sizeof(p);
	p.cfgFlags = XNET_STARTUP_BYPASS_SECURITY;
	// Closed sockets linger and count against the stream sockets, and Explorer opens many.
	p.cfgSockMaxStreamSockets = 64;
	p.cfgSockDefaultRecvBufsizeInK = 64;
	p.cfgSockDefaultSendBufsizeInK = 64;
	int a = XNetStartup(&p);
	WSADATA wsa;
	int b = WSAStartup(MAKEWORD(2, 2), &wsa);
	log_line("net: XNetStartup %d, WSAStartup %d", a, b);
}

int
net_listen(int port)
{
	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if(s == INVALID_SOCKET){
		log_line("net: socket() failed, error %d", WSAGetLastError());
		return -1;
	}
	BOOL one = TRUE;
	setsockopt(s, SOL_SOCKET, SO_INSECURE_A, (const char*)&one, sizeof(one));
	setsockopt(s, SOL_SOCKET, SO_INSECURE_B, (const char*)&one, sizeof(one));
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
	sockaddr_in a;
	ZeroMemory(&a, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons((u_short)port);
	a.sin_addr.s_addr = INADDR_ANY;
	if(bind(s, (sockaddr*)&a, sizeof(a)) != 0 || listen(s, 5) != 0){	// 5: the most the console takes
		log_line("net: port %d: bind/listen failed, error %d", port, WSAGetLastError());
		closesocket(s);
		return -1;
	}
	return (int)s;
}

int
net_accept(int listener, char *peer, int peerSize)
{
	sockaddr_in a;
	int len = sizeof(a);	// never NULL: Xenia fails accept without an address
	SOCKET s = accept((SOCKET)listener, (sockaddr*)&a, &len);
	if(s == INVALID_SOCKET)
		return -1;
	BYTE *ip = (BYTE*)&a.sin_addr;
	snprintf(peer, peerSize, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
	return (int)s;
}

int
net_recv(int s, char *buf, int size, int timeoutMs)
{
	fd_set set;
	FD_ZERO(&set);
	FD_SET((SOCKET)s, &set);
	timeval tv = { timeoutMs / 1000, timeoutMs % 1000 * 1000 };
	int r = select(1024, &set, NULL, NULL, &tv);	// nfds: ignored by the console, needed by Xenia
	if(r == 0)
		return NET_TIMEOUT;
	if(r < 0)
		return NET_ERROR;
	int n = recv((SOCKET)s, buf, size, 0);
	return n > 0 ? n : n == 0 ? NET_CLOSED : NET_ERROR;
}

bool
net_send(int s, const char *buf, int size)
{
	while(size > 0){
		int n = send((SOCKET)s, buf, size, 0);
		if(n <= 0)
			return false;
		buf += n;
		size -= n;
	}
	return true;
}

void
net_close(int s)
{
	shutdown((SOCKET)s, SD_SEND);
	closesocket((SOCKET)s);
}

bool
net_address(char *out, int size)
{
	XNADDR xna;
	DWORD st = XNetGetTitleXnAddr(&xna);
	// Not the link status: Xenia reports no link while its sockets work.
	if(st == XNET_GET_XNADDR_PENDING || st & XNET_GET_XNADDR_NONE)
		return false;
	BYTE *ip = (BYTE*)&xna.ina;
	snprintf(out, size, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
	return true;
}
