#pragma once
#include "sys.h"
#include <string>

// One client connection: reading requests and bodies, writing responses.

enum { HEAD_MAX = 16384, MAX_HEADERS = 64, IO_BUF = 1024 * 1024, RECV_TIMEOUT_MS = 60000 };

struct Header {
	const char *name, *value;
};

struct Conn;

struct Request {
	char method[16];
	char target[2048];
	char path[1024];	// the decoded server path (util.h url_to_path)
	Header headers[MAX_HEADERS];
	int numHeaders;
	bool http11, keepAlive;
	bool chunked;
	bool hasLength;
	u64 length;	// Content-Length
	const char *header(const char *name) const;	// NULL when absent
};

struct Conn {
	int s;
	int slot;	// in the server's status table
	char peer[24];
	char head[HEAD_MAX + 1];
	int headLen;	// bytes in head: the request head, then the start of the body or the next request
	int bodyStart;	// where the current body begins in head
	char *io;	// IO_BUF bytes for file transfers
	char *io2;	// a second one for uploads that overlap the network and the drive, made on first use
	// The body reader.
	u64 bodyLeft;	// Content-Length bytes not read yet, or of the current chunk
	bool bodyChunked, bodyDone, bodyFailed;
	bool responded;
};

// Reads the next request head. REQ_OK: got one; REQ_GONE: the client left or idled out; otherwise an
// HTTP status to answer with (400, 431...).
enum { REQ_OK = 0, REQ_GONE = -1 };
int http_read_request(Conn &c, Request &r);
// The body: up to size bytes, 0 at its end, -1 when the client broke off or sent garbage.
int http_read_body(Conn &c, char *buf, int size);
bool http_read_body_all(Conn &c, std::string &out, size_t max);	// false: too big or broken
void http_discard_body(Conn &c);

// A complete response. extra: header lines, each ending in "\r\n".
bool http_respond(Conn &c, const Request &r, int status, const char *extra, const char *type, const char *body, size_t len);
bool http_respond_text(Conn &c, const Request &r, int status, const char *text);
// The head of a response whose body follows through http_send.
bool http_respond_head(Conn &c, const Request &r, int status, const char *extra, const char *type, u64 len);
bool http_send(Conn &c, const char *buf, int len);
const char *http_reason(int status);

extern bool httpTrace;	// log every request's headers and every response's status (a test switch)
