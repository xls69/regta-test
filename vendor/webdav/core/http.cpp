#include "http.h"
#include "net.h"
#include "server.h"
#include "util.h"
#include <string.h>
#include <stdlib.h>

bool httpTrace;

const char *
Request::header(const char *name) const
{
	for(int i = 0; i < numHeaders; i++)
		if(str_ieq(headers[i].name, name))
			return headers[i].value;
	return NULL;
}

// Waits for bytes after the ones in head[0..headLen).
static int
fill(Conn &c)
{
	if(c.headLen >= HEAD_MAX)
		return NET_ERROR;
	int n = net_recv(c.s, c.head + c.headLen, HEAD_MAX - c.headLen, RECV_TIMEOUT_MS);
	if(n > 0)
		c.headLen += n;
	return n;
}

static char *
trim(char *s)
{
	while(*s == ' ' || *s == '\t')
		s++;
	char *e = s + strlen(s);
	while(e > s && (e[-1] == ' ' || e[-1] == '\t'))
		*--e = '\0';
	return s;
}

int
http_read_request(Conn &c, Request &r)
{
	// What the last request left in the buffer (a pipelined request) moves to the front.
	if(c.bodyStart > 0){
		memmove(c.head, c.head + c.bodyStart, c.headLen - c.bodyStart);
		c.headLen -= c.bodyStart;
		c.bodyStart = 0;
	}
	c.responded = false;
	char *end;
	for(;;){
		c.head[c.headLen] = '\0';
		// Blank lines before a request are allowed (RFC 7230 3.5).
		int skip = 0;
		while(skip < c.headLen && (c.head[skip] == '\r' || c.head[skip] == '\n'))
			skip++;
		if(skip){
			memmove(c.head, c.head + skip, c.headLen - skip);
			c.headLen -= skip;
			c.head[c.headLen] = '\0';
		}
		end = strstr(c.head, "\r\n\r\n");
		if(end)
			break;
		if(c.headLen >= HEAD_MAX)
			return 431;
		int n = fill(c);
		if(n <= 0)
			return c.headLen > 0 && n == NET_TIMEOUT ? 408 : REQ_GONE;
	}
	c.bodyStart = (int)(end - c.head) + 4;
	*end = '\0';

	// The request line.
	char *line = c.head, *next = strstr(line, "\r\n");
	if(next){
		*next = '\0';
		next += 2;
	}
	char *sp1 = strchr(line, ' '), *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
	if(!sp1 || !sp2)
		return 400;
	*sp1 = *sp2 = '\0';
	str_copy(r.method, sizeof(r.method), line);
	str_copy(r.target, sizeof(r.target), sp1 + 1);
	r.http11 = strcmp(sp2 + 1, "HTTP/1.1") == 0;
	if(!r.http11 && strcmp(sp2 + 1, "HTTP/1.0") != 0)
		return 400;
	if(strlen(sp1 + 1) >= sizeof(r.target))
		return 414;

	// Headers; continuation lines are obsolete and refused.
	r.numHeaders = 0;
	for(line = next; line && *line; line = next){
		next = strstr(line, "\r\n");
		if(next){
			*next = '\0';
			next += 2;
		}
		char *colon = strchr(line, ':');
		if(!colon || line[0] == ' ' || line[0] == '\t')
			return 400;
		if(r.numHeaders >= MAX_HEADERS)
			return 431;
		*colon = '\0';
		r.headers[r.numHeaders].name = line;
		r.headers[r.numHeaders].value = trim(colon + 1);
		r.numHeaders++;
	}

	const char *conn = r.header("Connection");
	r.keepAlive = r.http11 ? !(conn && str_ieq(conn, "close")) : (conn && str_ieq(conn, "keep-alive"));
	const char *te = r.header("Transfer-Encoding");
	r.chunked = te && strstr(te, "chunked");
	const char *cl = r.header("Content-Length");
	r.hasLength = cl != NULL;
	r.length = 0;
	if(cl){
		char *e;
		r.length = strtoull(cl, &e, 10);
		if(*e || *cl == '-' || *cl == '\0')
			return 400;
	}
	if(!url_to_path(r.target, r.path, sizeof(r.path)))
		return 400;

	c.bodyChunked = r.chunked;
	c.bodyLeft = r.chunked ? 0 : r.length;
	c.bodyDone = !r.chunked && r.length == 0;
	c.bodyFailed = false;

	// A client that waits for "100 Continue" before sending a big body gets it now.
	const char *expect = r.header("Expect");
	if(expect && str_ieq(expect, "100-continue") && !c.bodyDone){
		static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";
		net_send(c.s, cont, sizeof(cont) - 1);
	}
	return REQ_OK;
}

// Bytes already in head past bodyStart, or fresh from the socket.
static int
raw_read(Conn &c, char *buf, int size)
{
	int have = c.headLen - c.bodyStart;
	if(have > 0){
		int n = have < size ? have : size;
		memcpy(buf, c.head + c.bodyStart, n);
		c.bodyStart += n;
		return n;
	}
	c.bodyStart = c.headLen = 0;
	int n = net_recv(c.s, buf, size, RECV_TIMEOUT_MS);
	return n > 0 ? n : -1;
}

// A line of the chunked encoding (size line or trailer), without its CRLF.
static bool
raw_line(Conn &c, char *line, int size)
{
	int n = 0;
	for(;;){
		char ch;
		if(raw_read(c, &ch, 1) != 1)
			return false;
		if(ch == '\n')
			break;
		if(ch != '\r' && n < size - 1)
			line[n++] = ch;
	}
	line[n] = '\0';
	return true;
}

int
http_read_body(Conn &c, char *buf, int size)
{
	if(c.bodyFailed)
		return -1;
	if(c.bodyDone)
		return 0;
	if(c.bodyChunked && c.bodyLeft == 0){
		char line[128];
		if(!raw_line(c, line, sizeof(line))){
			c.bodyFailed = true;
			return -1;
		}
		char *e;
		c.bodyLeft = strtoull(line, &e, 16);
		if(e == line){
			c.bodyFailed = true;
			return -1;
		}
		if(c.bodyLeft == 0){
			do{	// trailers up to the blank line
				if(!raw_line(c, line, sizeof(line))){
					c.bodyFailed = true;
					return -1;
				}
			}while(line[0]);
			c.bodyDone = true;
			return 0;
		}
	}
	int want = c.bodyLeft < (u64)size ? (int)c.bodyLeft : size;
	int n = raw_read(c, buf, want);
	if(n <= 0){
		c.bodyFailed = true;
		return -1;
	}
	c.bodyLeft -= n;
	if(c.bodyLeft == 0){
		if(c.bodyChunked){
			char crlf[8];
			if(!raw_line(c, crlf, sizeof(crlf)) || crlf[0]){
				c.bodyFailed = true;
				return -1;
			}
		}else
			c.bodyDone = true;
	}
	return n;
}

bool
http_read_body_all(Conn &c, std::string &out, size_t max)
{
	out.clear();
	char buf[4096];
	for(;;){
		int n = http_read_body(c, buf, sizeof(buf));
		if(n < 0)
			return false;
		if(n == 0)
			return true;
		if(out.size() + n > max)
			return false;
		out.append(buf, n);
	}
}

void
http_discard_body(Conn &c)
{
	while(http_read_body(c, c.io, IO_BUF) > 0)
		;
}

const char *
http_reason(int status)
{
	switch(status){
	case 100: return "Continue";
	case 200: return "OK";
	case 201: return "Created";
	case 204: return "No Content";
	case 206: return "Partial Content";
	case 207: return "Multi-Status";
	case 400: return "Bad Request";
	case 401: return "Unauthorized";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 405: return "Method Not Allowed";
	case 408: return "Request Timeout";
	case 409: return "Conflict";
	case 412: return "Precondition Failed";
	case 413: return "Payload Too Large";
	case 414: return "URI Too Long";
	case 415: return "Unsupported Media Type";
	case 416: return "Range Not Satisfiable";
	case 423: return "Locked";
	case 424: return "Failed Dependency";
	case 431: return "Request Header Fields Too Large";
	case 500: return "Internal Server Error";
	case 501: return "Not Implemented";
	case 502: return "Bad Gateway";
	case 503: return "Service Unavailable";
	case 507: return "Insufficient Storage";
	}
	return "Unknown";
}

bool
http_respond_head(Conn &c, const Request &r, int status, const char *extra, const char *type, u64 len)
{
	char date[32], head[4096];
	http_date(time_unix(), date);
	c.responded = true;
	// A body left unread (an early error) would be taken for the next request: close instead.
	if(!c.bodyDone && !c.bodyFailed && (c.bodyChunked || c.bodyLeft > 0))
		const_cast<Request&>(r).keepAlive = false;
	if(c.bodyFailed)
		const_cast<Request&>(r).keepAlive = false;
	int n = snprintf(head, sizeof(head),
		"HTTP/1.1 %d %s\r\nDate: %s\r\nServer: webdav-xenon\r\n%s%s%s%sContent-Length: %llu\r\n%s\r\n",
		status, http_reason(status), date, extra ? extra : "",
		type ? "Content-Type: " : "", type ? type : "", type ? "\r\n" : "",
		len, r.keepAlive ? "" : "Connection: close\r\n");
	if(n >= (int)sizeof(head))
		return false;
	if(httpTrace)
		log_line("%s: -> %d %s, %llu bytes%s", c.peer, status, r.method, len, r.keepAlive ? "" : ", closing");
	return http_send(c, head, n);
}

bool
http_send(Conn &c, const char *buf, int len)
{
	return net_send(c.s, buf, len);
}

bool
http_respond(Conn &c, const Request &r, int status, const char *extra, const char *type, const char *body, size_t len)
{
	if(!http_respond_head(c, r, status, extra, type, len))
		return false;
	return len == 0 || strcmp(r.method, "HEAD") == 0 || http_send(c, body, (int)len);
}

bool
http_respond_text(Conn &c, const Request &r, int status, const char *text)
{
	char body[512];
	int n = snprintf(body, sizeof(body), "%d %s\n%s%s", status, http_reason(status), text ? text : "", text ? "\n" : "");
	return http_respond(c, r, status, NULL, "text/plain; charset=utf-8", body, n);
}
