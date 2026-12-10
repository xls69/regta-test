// The WebDAV methods (RFC 4918, class 1 and 2) over fs.h, as Windows Explorer, Linux file managers,
// Total Commander and Android clients use them.
#include "dav.h"
#include "auth.h"
#include "fs.h"
#include "locks.h"
#include "server.h"
#include "util.h"
#include "xmlmini.h"
#include <string.h>
#include <stdlib.h>
#include <vector>

static const char DAV_NS[] = "DAV:", MS_NS[] = "urn:schemas-microsoft-com:";
static const char XML_TYPE[] = "application/xml; charset=utf-8";
static const size_t XML_BODY_MAX = 64 * 1024;

// ---- resources ----

// What a server path is: the root lists drives, "Hdd1" is a drive, the rest are files and folders.
static FsResult
stat_path(const char *path, FsStat *st)
{
	if(!path[0]){
		st->isDir = true;
		st->size = 0;
		st->mtime = st->ctime = time_unix();
		return FS_OK;
	}
	return fs_stat(path, st);
}

static bool
is_drive_root(const char *path)
{
	return path[0] && !strchr(path, '/');
}

static void
make_etag(const FsStat &st, char out[48])
{
	snprintf(out, 48, "\"%llx-%llx\"", (u64)st.size, (u64)st.mtime);
}

// ---- the If header (RFC 4918 10.4) ----

// True when the header's conditions hold. Untagged lists apply to the request's resource; a tagged
// list to the resource of its tag. A state token holds when it is a live lock on that resource, an
// entity tag when it is the resource's.
static bool
if_holds(const char *h, const char *requestPath)
{
	char resource[1024];
	str_copy(resource, sizeof(resource), requestPath);
	const char *p = h;
	bool any = false;
	for(;;){
		while(*p == ' ' || *p == '\t' || *p == ',')
			p++;
		if(!*p)
			break;
		if(*p == '<'){	// a tag: the lists after it are about that resource
			const char *e = strchr(p, '>');
			if(!e)
				return false;
			std::string tag(p + 1, e - p - 1);
			if(!url_to_path(tag.c_str(), resource, sizeof(resource)))
				return false;
			p = e + 1;
			continue;
		}
		if(*p != '(')
			return false;
		p++;
		bool listTrue = true;
		for(;;){
			while(*p == ' ' || *p == '\t')
				p++;
			if(*p == ')'){
				p++;
				break;
			}
			bool negate = false;
			if(strncmp(p, "Not", 3) == 0){
				negate = true;
				p += 3;
				while(*p == ' ' || *p == '\t')
					p++;
			}
			bool holds;
			if(*p == '<'){
				const char *e = strchr(p, '>');
				if(!e)
					return false;
				std::string token(p + 1, e - p - 1);
				holds = lock_is_token_of(resource, token);
				p = e + 1;
			}else if(*p == '['){
				const char *e = strchr(p, ']');
				if(!e)
					return false;
				std::string etag(p + 1, e - p - 1);
				FsStat st;
				char mine[48];
				holds = false;
				if(stat_path(resource, &st) == FS_OK){
					make_etag(st, mine);
					holds = etag == mine || (etag.compare(0, 2, "W/") == 0 && etag.substr(2) == mine);
				}
				p = e + 1;
			}else
				return false;
			if(negate)
				holds = !holds;
			listTrue = listTrue && holds;
		}
		any = any || listTrue;
	}
	return any;
}

// Whether a change to path may go ahead: 0, or the status that refuses it.
static int
may_write(const Request &r, const char *path, bool deep)
{
	if(!fs_drive_writable(path))
		return 403;
	const char *ifh = r.header("If");
	if(ifh && !if_holds(ifh, r.path))
		return 412;
	if(!lock_allows(path, deep, ifh ? ifh : ""))
		return 423;
	return 0;
}

static int
fs_status(FsResult e)
{
	switch(e){
	case FS_OK: return 200;
	case FS_NOT_FOUND: return 409;
	case FS_EXISTS: return 405;
	case FS_DENIED: return 403;
	case FS_FULL: return 507;
	case FS_NOT_EMPTY: return 409;
	case FS_BAD_NAME: return 403;
	default: return 500;
	}
}

static const char *
fs_error_text(FsResult e)
{
	return fs_error_en(e);
}

// A new name on a drive: why it cannot be (an event kind), or EV_NONE. Also the whole path's length.
static int
new_name_problem(const char *path)
{
	int problem = fatx_name_problem(path_leaf(path));
	if(problem != EV_NONE)
		return problem;
	if(strlen(path) > FATX_MAX_PATH)
		return EV_PATH_LONG;
	return EV_NONE;
}

static bool
refuse_name(Conn &c, const Request &r, const char *path, int problem)
{
	ServerEvent e;
	memset(&e, 0, sizeof(e));
	str_copy(e.name, sizeof(e.name), path_leaf(path));
	char text[256];
	event_format(e, event_template_en((EventKind)problem), "", text, sizeof(text));
	server_event((EventKind)problem, path_leaf(path));
	return http_respond_text(c, r, 403, text);
}

// ---- trees ----

static FsResult
delete_tree(const char *path)
{
	FsStat st;
	FsResult e = fs_stat(path, &st);
	if(e != FS_OK)
		return e;
	if(!st.isDir)
		return fs_remove(path);
	std::vector<std::string> names;
	FsDir *dir;
	if((e = fs_opendir(path, &dir)) != FS_OK)
		return e;
	char name[256];
	FsStat child;
	while(fs_readdir(dir, name, sizeof(name), &child))
		names.push_back(name);
	fs_closedir(dir);
	for(size_t i = 0; i < names.size(); i++){
		char sub[1024];
		path_join(sub, sizeof(sub), path, names[i].c_str());
		if((e = delete_tree(sub)) != FS_OK)
			return e;
	}
	return fs_rmdir(path);
}

static FsResult
copy_file(Conn &c, const char *from, const char *to, const FsStat &st)
{
	FsFile *in, *out;
	FsResult e = fs_open_read(from, &in);
	if(e != FS_OK)
		return e;
	if((e = fs_create(to, &out)) != FS_OK){
		fs_close(in);
		return e;
	}
	u64 done = 0;
	for(;;){
		int n = fs_read(in, c.io, IO_BUF);
		if(n < 0){
			e = FS_IO;
			break;
		}
		if(n == 0)
			break;
		if((e = fs_write(out, c.io, n)) != FS_OK)
			break;
		done += n;
		server_progress(c.slot, "COPY", to, done, st.size);
	}
	fs_close(in);
	FsResult closed = fs_close(out);
	if(e == FS_OK)
		e = closed;
	if(e != FS_OK)
		fs_remove(to);
	else
		fs_set_mtime(to, st.mtime);
	return e;
}

static FsResult
copy_tree(Conn &c, const char *from, const char *to, bool deep)
{
	FsStat st;
	FsResult e = fs_stat(from, &st);
	if(e != FS_OK)
		return e;
	if(!st.isDir)
		return copy_file(c, from, to, st);
	if((e = fs_mkdir(to)) != FS_OK)
		return e;
	if(!deep)
		return FS_OK;
	std::vector<std::string> names;
	FsDir *dir;
	if((e = fs_opendir(from, &dir)) != FS_OK)
		return e;
	char name[256];
	FsStat child;
	while(fs_readdir(dir, name, sizeof(name), &child))
		names.push_back(name);
	fs_closedir(dir);
	for(size_t i = 0; i < names.size(); i++){
		char a[1024], b[1024];
		path_join(a, sizeof(a), from, names[i].c_str());
		path_join(b, sizeof(b), to, names[i].c_str());
		if((e = copy_tree(c, a, b, true)) != FS_OK)
			return e;
	}
	return FS_OK;
}

// ---- PROPFIND / PROPPATCH ----

struct PropName {
	std::string ns, name;
};

struct PropContext {
	const char *path;
	FsStat st;
	bool spaceKnown;	// the drive's free space, fetched once per request
	u64 freeBytes, totalBytes;
};

// The value of a live property of the resource, into xml as a complete element; false for a
// property the server does not have.
static bool
prop_value(PropContext &ctx, const std::string &ns, const std::string &name, std::string &xml)
{
	const FsStat &st = ctx.st;
	char buf[64];
	if(ns == DAV_NS){
		if(name == "resourcetype"){
			xml += st.isDir ? "<D:resourcetype><D:collection/></D:resourcetype>" : "<D:resourcetype/>";
		}else if(name == "getcontentlength" && !st.isDir){
			snprintf(buf, sizeof(buf), "%llu", st.size);
			xml += "<D:getcontentlength>" + std::string(buf) + "</D:getcontentlength>";
		}else if(name == "getlastmodified"){
			http_date(st.mtime, buf);
			xml += "<D:getlastmodified>" + std::string(buf) + "</D:getlastmodified>";
		}else if(name == "creationdate"){
			iso_date(st.ctime, buf);
			xml += "<D:creationdate>" + std::string(buf) + "</D:creationdate>";
		}else if(name == "displayname"){
			xml += "<D:displayname>" + xml_escape(ctx.path[0] ? path_leaf(ctx.path) : "Xbox 360") + "</D:displayname>";
		}else if(name == "getetag" && !st.isDir){
			make_etag(st, buf);
			xml += "<D:getetag>" + xml_escape(buf) + "</D:getetag>";
		}else if(name == "getcontenttype" && !st.isDir){
			xml += "<D:getcontenttype>application/octet-stream</D:getcontenttype>";
		}else if(name == "supportedlock"){
			xml += "<D:supportedlock>"
				"<D:lockentry><D:lockscope><D:exclusive/></D:lockscope><D:locktype><D:write/></D:locktype></D:lockentry>"
				"<D:lockentry><D:lockscope><D:shared/></D:lockscope><D:locktype><D:write/></D:locktype></D:lockentry>"
				"</D:supportedlock>";
		}else if(name == "lockdiscovery"){
			xml += "<D:lockdiscovery>" + lock_discovery(ctx.path) + "</D:lockdiscovery>";
		}else if((name == "quota-available-bytes" || name == "quota-used-bytes") && ctx.path[0]){
			if(!ctx.spaceKnown){
				if(!fs_space(ctx.path, &ctx.freeBytes, &ctx.totalBytes))
					return false;
				ctx.spaceKnown = true;
			}
			snprintf(buf, sizeof(buf), "%llu", name == "quota-available-bytes" ? ctx.freeBytes : ctx.totalBytes - ctx.freeBytes);
			xml += "<D:" + name + ">" + buf + "</D:" + name + ">";
		}else
			return false;
		return true;
	}
	if(ns == MS_NS){
		if(name == "Win32FileAttributes"){
			unsigned attr = st.isDir ? 0x10 : 0x20;
			if(!fs_drive_writable(ctx.path))
				attr |= 0x01;	// read-only
			snprintf(buf, sizeof(buf), "%08X", attr);
			xml += "<Z:Win32FileAttributes>" + std::string(buf) + "</Z:Win32FileAttributes>";
		}else if(name == "Win32CreationTime" || name == "Win32LastModifiedTime" || name == "Win32LastAccessTime"){
			http_date(name == "Win32CreationTime" ? st.ctime : st.mtime, buf);
			xml += "<Z:" + name + ">" + buf + "</Z:" + name + ">";
		}else
			return false;
		return true;
	}
	return false;
}

static const char *const ALLPROP[] = {
	"resourcetype", "getcontentlength", "getlastmodified", "creationdate", "displayname", "getetag",
	"getcontenttype", "supportedlock", "lockdiscovery",
};
enum { NUM_ALLPROP = sizeof(ALLPROP) / sizeof(ALLPROP[0]) };
enum PropMode { MODE_ALLPROP, MODE_PROPNAME, MODE_PROP };

static void
prop_element_for(const PropName &p, std::string &xml, const std::string &inner)
{
	if(p.ns == DAV_NS)
		xml += "<D:" + p.name + ">" + inner + "</D:" + p.name + ">";
	else if(p.ns == MS_NS)
		xml += "<Z:" + p.name + ">" + inner + "</Z:" + p.name + ">";
	else if(p.ns.empty())
		xml += "<" + p.name + " xmlns=\"\">" + inner + "</" + p.name + ">";
	else
		xml += "<X:" + p.name + " xmlns:X=\"" + xml_escape(p.ns.c_str()) + "\">" + inner + "</X:" + p.name + ">";
}

static void
propfind_response(PropContext &ctx, PropMode mode, const std::vector<PropName> &wanted, std::string &xml)
{
	xml += "<D:response><D:href>" + xml_escape(path_to_href(ctx.path, ctx.st.isDir).c_str()) + "</D:href>";
	std::string found, missing;
	if(mode == MODE_PROP){
		for(size_t i = 0; i < wanted.size(); i++)
			if(!prop_value(ctx, wanted[i].ns, wanted[i].name, found))
				prop_element_for(wanted[i], missing, "");
	}else
		for(int i = 0; i < NUM_ALLPROP; i++){
			std::string value;
			if(!prop_value(ctx, DAV_NS, ALLPROP[i], value))
				continue;
			if(mode == MODE_ALLPROP)
				found += value;
			else
				found += std::string("<D:") + ALLPROP[i] + "/>";
		}
	if(!found.empty())
		xml += "<D:propstat><D:prop>" + found + "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat>";
	if(!missing.empty())
		xml += "<D:propstat><D:prop>" + missing + "</D:prop><D:status>HTTP/1.1 404 Not Found</D:status></D:propstat>";
	xml += "</D:response>";
}

static const char MULTISTATUS_OPEN[] =
	"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<D:multistatus xmlns:D=\"DAV:\" xmlns:Z=\"urn:schemas-microsoft-com:\">";

static bool
do_propfind(Conn &c, Request &r)
{
	std::string body;
	if(!http_read_body_all(c, body, XML_BODY_MAX))
		return http_respond_text(c, r, 400, "request body too big or broken");
	PropMode mode = MODE_ALLPROP;
	std::vector<PropName> wanted;
	if(!body.empty()){
		std::vector<XmlElem> e;
		int root;
		if(!xml_parse(body.data(), body.size(), e) || (root = xml_child(e, -1, DAV_NS, "propfind")) < 0)
			return http_respond_text(c, r, 400, "malformed PROPFIND body");
		int prop = xml_child(e, root, DAV_NS, "prop");
		if(xml_child(e, root, DAV_NS, "propname") >= 0)
			mode = MODE_PROPNAME;
		else if(prop >= 0){
			mode = MODE_PROP;
			for(size_t i = 0; i < e.size(); i++)
				if(e[i].parent == prop){
					PropName p;
					p.ns = e[i].ns;
					p.name = e[i].name;
					wanted.push_back(p);
				}
		}
	}
	const char *depthH = r.header("Depth");
	int depth = !depthH || str_ieq(depthH, "infinity") ? 2 : atoi(depthH);
	if(depth > 1){
		static const char finite[] = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
			"<D:error xmlns:D=\"DAV:\"><D:propfind-finite-depth/></D:error>";
		return http_respond(c, r, 403, NULL, XML_TYPE, finite, sizeof(finite) - 1);
	}

	PropContext ctx;
	ctx.path = r.path;
	ctx.spaceKnown = false;
	FsResult fe = stat_path(r.path, &ctx.st);
	if(fe != FS_OK)
		return http_respond_text(c, r, fe == FS_NOT_FOUND ? 404 : fs_status(fe), fs_error_text(fe));
	std::string xml = MULTISTATUS_OPEN;
	propfind_response(ctx, mode, wanted, xml);
	if(depth == 1 && ctx.st.isDir){
		char child[1024];
		PropContext cc = ctx;
		cc.path = child;
		if(!r.path[0]){
			FsDrive drives[32];
			int n = fs_drives(drives, 32);
			for(int i = 0; i < n; i++){
				str_copy(child, sizeof(child), drives[i].name);
				cc.spaceKnown = false;
				if(fs_stat(child, &cc.st) == FS_OK)
					propfind_response(cc, mode, wanted, xml);
			}
		}else{
			FsDir *dir;
			if((fe = fs_opendir(r.path, &dir)) != FS_OK)
				return http_respond_text(c, r, fs_status(fe), fs_error_text(fe));
			char name[256];
			while(fs_readdir(dir, name, sizeof(name), &cc.st)){
				path_join(child, sizeof(child), r.path, name);
				propfind_response(cc, mode, wanted, xml);	// the free space of the same drive is kept
			}
			fs_closedir(dir);
		}
	}
	xml += "</D:multistatus>\n";
	return http_respond(c, r, 207, NULL, XML_TYPE, xml.data(), xml.size());
}

struct PropChange {
	PropName p;
	std::string value;
	bool set;
};

// Only the Windows file times can be set (Explorer sets them after a copy); other properties cannot
// be stored, and the request fails as a whole then (RFC 4918 9.2).
static bool
do_proppatch(Conn &c, Request &r)
{
	std::string body;
	if(!http_read_body_all(c, body, XML_BODY_MAX))
		return http_respond_text(c, r, 400, "request body too big or broken");
	FsStat st;
	FsResult fe = stat_path(r.path, &st);
	if(fe != FS_OK)
		return http_respond_text(c, r, 404, fs_error_text(fe));
	int w = may_write(r, r.path, false);
	if(w)
		return http_respond_text(c, r, w, NULL);
	std::vector<XmlElem> e;
	int root;
	if(!xml_parse(body.data(), body.size(), e) || (root = xml_child(e, -1, DAV_NS, "propertyupdate")) < 0)
		return http_respond_text(c, r, 400, "malformed PROPPATCH body");
	std::vector<PropChange> changes;
	bool refused = false;
	for(size_t i = 0; i < e.size(); i++){
		if(e[i].parent != root || e[i].ns != DAV_NS || (e[i].name != "set" && e[i].name != "remove"))
			continue;
		int prop = xml_child(e, (int)i, DAV_NS, "prop");
		for(size_t k = 0; prop >= 0 && k < e.size(); k++)
			if(e[k].parent == prop){
				PropChange ch;
				ch.p.ns = e[k].ns;
				ch.p.name = e[k].name;
				ch.value = xml_text(body.c_str(), e[k]);
				ch.set = e[i].name == "set";
				bool win32 = ch.p.ns == MS_NS && ch.p.name.compare(0, 5, "Win32") == 0;
				if(!win32)
					refused = true;
				changes.push_back(ch);
			}
	}
	if(!refused)
		for(size_t i = 0; i < changes.size(); i++){
			s64 t;
			if(changes[i].set && changes[i].p.name == "Win32LastModifiedTime" && parse_http_date(changes[i].value.c_str(), &t))
				fs_set_mtime(r.path, t);	// best effort: a drive that keeps no such time still copies
		}
	std::string ok, failed, dependent;
	for(size_t i = 0; i < changes.size(); i++){
		bool win32 = changes[i].p.ns == MS_NS;
		prop_element_for(changes[i].p, !refused ? ok : win32 ? dependent : failed, "");
	}
	std::string xml = MULTISTATUS_OPEN;
	xml += "<D:response><D:href>" + xml_escape(path_to_href(r.path, st.isDir).c_str()) + "</D:href>";
	if(!ok.empty())
		xml += "<D:propstat><D:prop>" + ok + "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat>";
	if(!failed.empty())
		xml += "<D:propstat><D:prop>" + failed + "</D:prop><D:status>HTTP/1.1 403 Forbidden</D:status></D:propstat>";
	if(!dependent.empty())
		xml += "<D:propstat><D:prop>" + dependent + "</D:prop><D:status>HTTP/1.1 424 Failed Dependency</D:status></D:propstat>";
	xml += "</D:response></D:multistatus>\n";
	return http_respond(c, r, 207, NULL, XML_TYPE, xml.data(), xml.size());
}

// ---- GET / HEAD ----

static bool
get_listing(Conn &c, Request &r)
{
	std::string html = "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>Xbox 360 /" +
		xml_escape(r.path) + "</title></head><body><h1>Xbox 360 /" + xml_escape(r.path) + "</h1><ul>\n";
	if(r.path[0]){
		char parent[1024];
		path_parent(r.path, parent, sizeof(parent));
		html += "<li><a href=\"" + xml_escape(path_to_href(parent, true).c_str()) + "\">..</a></li>\n";
	}
	char child[1024], name[256];
	if(!r.path[0]){
		FsDrive drives[32];
		int n = fs_drives(drives, 32);
		for(int i = 0; i < n; i++)
			html += "<li><a href=\"" + xml_escape(path_to_href(drives[i].name, true).c_str()) + "\">" +
				xml_escape(drives[i].name) + "/</a>" + (drives[i].writable ? "" : " (read-only)") + "</li>\n";
	}else{
		FsDir *dir;
		FsResult fe = fs_opendir(r.path, &dir);
		if(fe != FS_OK)
			return http_respond_text(c, r, fs_status(fe), fs_error_text(fe));
		FsStat st;
		while(fs_readdir(dir, name, sizeof(name), &st)){
			path_join(child, sizeof(child), r.path, name);
			char size[32] = "";
			if(!st.isDir)
				snprintf(size, sizeof(size), " %llu", st.size);
			html += "<li><a href=\"" + xml_escape(path_to_href(child, st.isDir).c_str()) + "\">" +
				xml_escape(name) + (st.isDir ? "/" : "") + "</a>" + size + "</li>\n";
		}
		fs_closedir(dir);
	}
	html += "</ul></body></html>\n";
	return http_respond(c, r, 200, NULL, "text/html; charset=utf-8", html.data(), html.size());
}

// A single "bytes=" range against size: false when absent or not understood (then the whole file).
// unsatisfiable: understood but outside the file.
static bool
parse_range(const char *h, u64 size, u64 &first, u64 &last, bool &unsatisfiable)
{
	unsatisfiable = false;
	if(!h || !str_istarts(h, "bytes=") || strchr(h, ','))
		return false;
	const char *p = h + 6;
	char *e;
	if(*p == '-'){	// the last N bytes
		u64 n = strtoull(p + 1, &e, 10);
		if(e == p + 1 || *e)
			return false;
		if(n == 0 || size == 0){
			unsatisfiable = true;
			return true;
		}
		first = n >= size ? 0 : size - n;
		last = size - 1;
		return true;
	}
	first = strtoull(p, &e, 10);
	if(e == p || *e != '-')
		return false;
	p = e + 1;
	if(*p){
		last = strtoull(p, &e, 10);
		if(*e || last < first)
			return false;
		if(last >= size)
			last = size - 1;
	}else
		last = size - 1;
	if(first >= size){
		unsatisfiable = true;
		return true;
	}
	return true;
}

static bool
do_get(Conn &c, Request &r)
{
	FsStat st;
	FsResult fe = stat_path(r.path, &st);
	if(fe != FS_OK)
		return http_respond_text(c, r, 404, NULL);
	if(st.isDir)
		return get_listing(c, r);
	char etag[48], date[32], extra[256];
	make_etag(st, etag);
	http_date(st.mtime, date);
	u64 first = 0, last = st.size ? st.size - 1 : 0;
	bool unsatisfiable, ranged = parse_range(r.header("Range"), st.size, first, last, unsatisfiable);
	const char *ifRange = r.header("If-Range");
	if(ranged && ifRange && strcmp(ifRange, etag) != 0 && strcmp(ifRange, date) != 0)
		ranged = false;	// the file changed since the client's first part: send it whole
	if(ranged && unsatisfiable){
		snprintf(extra, sizeof(extra), "Content-Range: bytes */%llu\r\n", st.size);
		return http_respond(c, r, 416, extra, NULL, NULL, 0);
	}
	FsFile *f;
	if((fe = fs_open_read(r.path, &f)) != FS_OK)
		return http_respond_text(c, r, fs_status(fe), fs_error_text(fe));
	u64 len = st.size ? last - first + 1 : 0;
	int n = snprintf(extra, sizeof(extra), "ETag: %s\r\nLast-Modified: %s\r\nAccept-Ranges: bytes\r\n", etag, date);
	if(ranged)
		snprintf(extra + n, sizeof(extra) - n, "Content-Range: bytes %llu-%llu/%llu\r\n", first, last, st.size);
	if(!http_respond_head(c, r, ranged ? 206 : 200, extra, "application/octet-stream", len) ||
	   strcmp(r.method, "HEAD") == 0 || len == 0){
		fs_close(f);
		return true;
	}
	if(first && !fs_seek(f, first)){
		fs_close(f);
		return false;
	}
	u64 sent = 0;
	bool ok = true;
	while(sent < len){
		int want = len - sent < (u64)IO_BUF ? (int)(len - sent) : IO_BUF;
		int got = fs_read(f, c.io, want);
		if(got <= 0 || !http_send(c, c.io, got)){	// a short file or a client gone: end the connection
			ok = false;
			break;
		}
		sent += got;
		server_traffic(0, got);
		server_progress(c.slot, "GET", r.path, sent, len);
	}
	fs_close(f);
	if(!ok)	// clients drop downloads on purpose (a file manager sniffing the type): the log, not the screen
		log_line("download of \"%s\" stopped after %llu of %llu bytes", path_leaf(r.path), sent, len);
	return ok;
}

// ---- PUT ----

struct PutWriter {
	FsFile *f;
	char *buf;
	int len;
	bool quit;
	Event *go, *done;
	FsResult result;
	double diskTime;
	unsigned writes;
};

static void
put_write(PutWriter &w)
{
	double t = time_seconds();
	FsResult e = fs_write(w.f, w.buf, w.len);
	w.diskTime += time_seconds() - t;
	w.writes++;
	if(e != FS_OK)
		w.result = e;
}

static void
put_writer(void *arg)
{
	PutWriter &w = *(PutWriter*)arg;
	for(;;){
		event_wait(w.go);
		if(w.quit)
			break;
		if(w.result == FS_OK)
			put_write(w);
		event_set(w.done);
	}
	event_set(w.done);
}

// The body goes into a temporary file next to the target, which replaces the target only once the
// whole body has arrived: a broken upload leaves the old file (or nothing), never half a file.
static bool
do_put(Conn &c, Request &r)
{
	if(!r.path[0] || is_drive_root(r.path))
		return http_respond_text(c, r, 405, "files go into a drive, not beside them");
	char parent[1024];
	path_parent(r.path, parent, sizeof(parent));
	FsStat st, pst;
	bool existed = fs_stat(r.path, &st) == FS_OK;
	if(existed && st.isDir)
		return http_respond_text(c, r, 405, "a folder has this name");
	if(stat_path(parent, &pst) != FS_OK || !pst.isDir)
		return http_respond_text(c, r, 409, "the folder does not exist");
	int problem = new_name_problem(r.path);
	if(problem != EV_NONE)
		return refuse_name(c, r, r.path, problem);
	int w = may_write(r, r.path, false);
	if(w)
		return http_respond_text(c, r, w, w == 403 ? "this drive is read-only" : NULL);
	if(r.hasLength && r.length > FATX_MAX_FILE){
		server_event(EV_TOO_BIG, path_leaf(r.path), r.length);
		return http_respond_text(c, r, 413, "the console's drives hold files of up to 4 GB");
	}
	u64 freeBytes, totalBytes;
	if(r.hasLength && fs_space(r.path, &freeBytes, &totalBytes) && r.length > freeBytes){
		server_event(EV_NO_SPACE, path_leaf(r.path), freeBytes, r.length);
		return http_respond_text(c, r, 507, "not enough free space on the drive");
	}

	static unsigned counter;
	char temp[1024], tempName[32];
	snprintf(tempName, sizeof(tempName), "~webdav-%u.tmp", ++counter);
	path_join(temp, sizeof(temp), parent, tempName);
	FsFile *f;
	FsResult fe = fs_create(temp, &f);
	if(fe != FS_OK){
		server_event(EV_CREATE_FAILED, path_leaf(r.path), 0, 0, fe);
		return http_respond_text(c, r, fs_status(fe), fs_error_text(fe));
	}
	// The network hands the body over in pieces of a few KB, and every write costs the console's
	// drives dearly, so a buffer fills up before it goes to the drive in one write. A body bigger than
	// one buffer also gets a writer thread and a second buffer: the drive writes one while the network
	// fills the other, so the client never waits for the drive (it saw the copy stall and jump).
	u64 got = 0;
	bool bodyBroken = false, bodyEnd = false;
	double netTime = 0, t0 = time_seconds();
	PutWriter pw;
	pw.f = f;
	pw.result = FS_OK;
	pw.diskTime = 0;
	pw.writes = 0;
	bool async = !r.hasLength || r.length > IO_BUF;
	if(async && !c.io2)
		c.io2 = (char*)malloc(IO_BUF);
	if(async && c.io2){
		pw.go = event_new();
		pw.done = event_new();
		if(!thread_start(put_writer, &pw)){
			event_free(pw.go);
			event_free(pw.done);
			async = false;
		}
	}else
		async = false;
	char *bufs[2] = { c.io, async ? c.io2 : c.io };
	int cur = 0;
	bool writing = false;
	while(!bodyEnd){
		char *buf = bufs[cur];
		int filled = 0;
		double t = time_seconds();
		while(filled < IO_BUF){
			int n = http_read_body(c, buf + filled, IO_BUF - filled);
			if(n < 0){
				bodyBroken = true;
				break;
			}
			if(n == 0){
				bodyEnd = true;
				break;
			}
			filled += n;
			got += n;
			server_traffic(n, 0);
			server_progress(c.slot, "PUT", r.path, got, r.hasLength ? r.length : 0);
		}
		netTime += time_seconds() - t;
		if(writing){	// the other buffer's write must be done before this one starts
			event_wait(pw.done);
			writing = false;
		}
		if(pw.result != FS_OK || bodyBroken)
			break;
		if(got > FATX_MAX_FILE){
			pw.result = FS_FULL;
			break;
		}
		if(filled > 0){
			pw.buf = buf;
			pw.len = filled;
			if(async){
				pw.quit = false;
				event_set(pw.go);
				writing = true;
				cur ^= 1;
			}else
				put_write(pw);
		}
	}
	if(writing)
		event_wait(pw.done);
	if(async){
		pw.quit = true;
		event_set(pw.go);
		event_wait(pw.done);	// the thread has let go of w
		event_free(pw.go);
		event_free(pw.done);
	}
	fe = pw.result;
	double t = time_seconds();
	FsResult closed = fs_close(f);
	double diskTime = pw.diskTime + time_seconds() - t;
	unsigned writes = pw.writes;
	if(got >= (1 << 20)){
		double all = time_seconds() - t0;
		log_line("put: \"%s\" %.1f MB in %.1f s (%.1f MB/s): network %.1f s, drive %.1f s in %u writes",
			path_leaf(r.path), got / 1e6, all, all > 0 ? got / 1e6 / all : 0.0, netTime, diskTime, writes);
	}
	if(fe == FS_OK)
		fe = closed;
	if(bodyBroken || fe != FS_OK){
		fs_remove(temp);
		if(bodyBroken){
			server_event(EV_UPLOAD_BROKE, path_leaf(r.path), got);
			return false;	// the client is gone or talks nonsense: drop the connection
		}
		if(got > FATX_MAX_FILE)
			server_event(EV_TOO_BIG, path_leaf(r.path), got);
		else
			server_event(EV_UPLOAD_FAILED, path_leaf(r.path), got, 0, fe);
		return http_respond_text(c, r, got > FATX_MAX_FILE ? 413 : fs_status(fe), fs_error_text(fe));
	}
	if(existed && (fe = fs_remove(r.path)) != FS_OK){
		fs_remove(temp);
		return http_respond_text(c, r, fs_status(fe), fs_error_text(fe));
	}
	if((fe = fs_rename(temp, r.path)) != FS_OK){
		fs_remove(temp);
		server_event(EV_RENAME_FAILED, path_leaf(r.path), 0, 0, fe);
		return http_respond_text(c, r, fs_status(fe), fs_error_text(fe));
	}
	FsStat now;
	char extra[96] = "";
	if(fs_stat(r.path, &now) == FS_OK){
		char etag[48];
		make_etag(now, etag);
		snprintf(extra, sizeof(extra), "ETag: %s\r\n", etag);
	}
	return http_respond(c, r, existed ? 204 : 201, extra, NULL, NULL, 0);
}

// ---- DELETE, MKCOL, COPY, MOVE ----

static bool
do_delete(Conn &c, Request &r)
{
	if(!r.path[0] || is_drive_root(r.path))
		return http_respond_text(c, r, 403, "a drive cannot be deleted");
	FsStat st;
	if(fs_stat(r.path, &st) != FS_OK)
		return http_respond_text(c, r, 404, NULL);
	int w = may_write(r, r.path, true);
	if(w)
		return http_respond_text(c, r, w, NULL);
	FsResult fe = delete_tree(r.path);
	lock_drop_tree(r.path);
	if(fe != FS_OK){
		server_event(EV_DELETE_FAILED, path_leaf(r.path), 0, 0, fe);
		return http_respond_text(c, r, fs_status(fe) == 409 ? 500 : fs_status(fe), fs_error_text(fe));
	}
	return http_respond(c, r, 204, NULL, NULL, NULL, 0);
}

static bool
do_mkcol(Conn &c, Request &r)
{
	std::string body;
	if(!http_read_body_all(c, body, XML_BODY_MAX) || !body.empty())
		return http_respond_text(c, r, 415, "MKCOL takes no body");
	FsStat st;
	if(stat_path(r.path, &st) == FS_OK)
		return http_respond_text(c, r, 405, "it exists already");
	if(is_drive_root(r.path))
		return http_respond_text(c, r, 403, "drives cannot be made");
	char parent[1024];
	path_parent(r.path, parent, sizeof(parent));
	if(stat_path(parent, &st) != FS_OK || !st.isDir)
		return http_respond_text(c, r, 409, "the parent folder does not exist");
	int problem = new_name_problem(r.path);
	if(problem != EV_NONE)
		return refuse_name(c, r, r.path, problem);
	int w = may_write(r, r.path, false);
	if(w)
		return http_respond_text(c, r, w, NULL);
	FsResult fe = fs_mkdir(r.path);
	if(fe != FS_OK)
		return http_respond_text(c, r, fs_status(fe), fs_error_text(fe));
	return http_respond(c, r, 201, NULL, NULL, NULL, 0);
}

const char *dav_write_root;

// Reading the whole console is what this server is for (a log, a dump, whatever Aurora left
// behind), but writing it is not: the credentials are a constant in the source, so anything on
// the LAN could delete another title's files. Writes are confined to the project's own directory.
// Case-insensitively, because FATX is, and a client may send any case it likes.
static bool
writable_path(const char *path)
{
	if(dav_write_root == NULL || dav_write_root[0] == '\0')
		return true;
	size_t n = strlen(dav_write_root);
	return _strnicmp(path, dav_write_root, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

static bool
do_copy_move(Conn &c, Request &r, bool move)
{
	const char *destH = r.header("Destination");
	char dest[1024];
	if(!destH || !url_to_path(destH, dest, sizeof(dest)))
		return http_respond_text(c, r, 400, "no usable Destination header");
	if(!r.path[0] || is_drive_root(r.path) || !dest[0] || is_drive_root(dest))
		return http_respond_text(c, r, 403, "drives cannot be copied or moved as a whole");
	if(strcmp(r.path, dest) == 0 || path_within(dest, r.path))
		return http_respond_text(c, r, 403, "source and destination overlap");
	if(!writable_path(dest))
		return http_respond_text(c, r, 403, "this build may only write inside its own directory");
	FsStat st;
	if(fs_stat(r.path, &st) != FS_OK)
		return http_respond_text(c, r, 404, NULL);
	const char *ow = r.header("Overwrite");
	bool overwrite = !ow || !str_ieq(ow, "F");
	const char *depthH = r.header("Depth");
	bool deep = !depthH || !str_ieq(depthH, "0");
	if(move && !deep && st.isDir)
		return http_respond_text(c, r, 400, "a folder moves with everything in it (Depth: infinity)");
	char parent[1024];
	path_parent(dest, parent, sizeof(parent));
	FsStat pst, dst;
	if(stat_path(parent, &pst) != FS_OK || !pst.isDir)
		return http_respond_text(c, r, 409, "the destination folder does not exist");
	int problem = new_name_problem(dest);
	if(problem != EV_NONE)
		return refuse_name(c, r, dest, problem);
	int w = may_write(r, dest, true);
	if(!w && move)
		w = may_write(r, r.path, true);
	if(w)
		return http_respond_text(c, r, w, NULL);
	bool existed = fs_stat(dest, &dst) == FS_OK;
	if(existed){
		if(!overwrite)
			return http_respond_text(c, r, 412, "the destination exists");
		FsResult fe = delete_tree(dest);
		lock_drop_tree(dest);
		if(fe != FS_OK)
			return http_respond_text(c, r, fs_status(fe), fs_error_text(fe));
	}
	FsResult fe = FS_IO;
	if(move){
		fe = fs_rename(r.path, dest);
		if(fe != FS_OK && fe != FS_DENIED && fe != FS_BAD_NAME){	// another drive: copy, then delete
			fe = copy_tree(c, r.path, dest, true);
			if(fe == FS_OK)
				fe = delete_tree(r.path);
		}
		if(fe == FS_OK)
			lock_drop_tree(r.path);
	}else
		fe = copy_tree(c, r.path, dest, deep);
	if(fe != FS_OK){
		server_event(move ? EV_MOVE_FAILED : EV_COPY_FAILED, path_leaf(r.path), 0, 0, fe);
		return http_respond_text(c, r, fs_status(fe) == 409 ? 500 : fs_status(fe), fs_error_text(fe));
	}
	return http_respond(c, r, existed ? 204 : 201, NULL, NULL, NULL, 0);
}

// ---- LOCK / UNLOCK ----

static int
lock_timeout(const Request &r)
{
	const char *h = r.header("Timeout");
	if(h && str_istarts(h, "Second-")){
		int t = atoi(h + 7);
		if(t > 0 && t < LOCK_MAX_TIMEOUT)
			return t;
	}
	return LOCK_MAX_TIMEOUT;
}

static bool
lock_reply(Conn &c, Request &r, int status, const std::string &token)
{
	std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<D:prop xmlns:D=\"DAV:\"><D:lockdiscovery>" +
		lock_describe(token.c_str(), r.path) + "</D:lockdiscovery></D:prop>\n";
	std::string extra = "Lock-Token: <" + token + ">\r\n";
	return http_respond(c, r, status, extra.c_str(), XML_TYPE, xml.data(), xml.size());
}

static bool
do_lock(Conn &c, Request &r)
{
	std::string body;
	if(!http_read_body_all(c, body, XML_BODY_MAX))
		return http_respond_text(c, r, 400, "request body too big or broken");
	int timeout = lock_timeout(r);
	if(body.empty()){	// a refresh: the token is in the If header
		const char *ifh = r.header("If");
		const char *a = ifh ? strchr(ifh, '<') : NULL, *b = a ? strchr(a, '>') : NULL;
		if(!b)
			return http_respond_text(c, r, 400, "a lock refresh needs its token in If");
		std::string token(a + 1, b - a - 1);
		if(!lock_refresh(r.path, token.c_str(), timeout))
			return http_respond_text(c, r, 412, "no such lock");
		return lock_reply(c, r, 200, token);
	}
	std::vector<XmlElem> e;
	int root;
	if(!xml_parse(body.data(), body.size(), e) || (root = xml_child(e, -1, DAV_NS, "lockinfo")) < 0)
		return http_respond_text(c, r, 400, "malformed LOCK body");
	int scope = xml_child(e, root, DAV_NS, "lockscope");
	bool exclusive = scope < 0 || xml_child(e, scope, DAV_NS, "shared") < 0;
	int ownerE = xml_child(e, root, DAV_NS, "owner");
	std::string owner = ownerE >= 0 ? body.substr(e[ownerE].innerStart, e[ownerE].innerEnd - e[ownerE].innerStart) : "";
	const char *depthH = r.header("Depth");
	bool deep = !depthH || !str_ieq(depthH, "0");

	if(!r.path[0] || is_drive_root(r.path))
		return http_respond_text(c, r, 403, "drives cannot be locked");
	FsStat st;
	bool exists = fs_stat(r.path, &st) == FS_OK;
	if(!exists){
		char parent[1024];
		path_parent(r.path, parent, sizeof(parent));
		FsStat pst;
		if(stat_path(parent, &pst) != FS_OK || !pst.isDir)
			return http_respond_text(c, r, 409, "the folder does not exist");
		int problem = new_name_problem(r.path);
		if(problem != EV_NONE)
			return refuse_name(c, r, r.path, problem);
	}
	int w = may_write(r, r.path, deep && (!exists || st.isDir));
	if(w == 403 || w == 412)
		return http_respond_text(c, r, w, NULL);
	std::string token;
	if(!lock_create(r.path, exclusive, deep, owner, timeout, token))
		return http_respond_text(c, r, 423, "locked by someone else");
	if(!exists){	// locking an unmapped name makes an empty file (RFC 4918 7.3)
		FsFile *f;
		FsResult fe = fs_create(r.path, &f);
		if(fe == FS_OK)
			fe = fs_close(f);
		if(fe != FS_OK){
			lock_release(r.path, token.c_str());
			return http_respond_text(c, r, fs_status(fe), fs_error_text(fe));
		}
	}
	return lock_reply(c, r, exists ? 200 : 201, token);
}

static bool
do_unlock(Conn &c, Request &r)
{
	const char *h = r.header("Lock-Token");
	const char *a = h ? strchr(h, '<') : NULL, *b = a ? strchr(a, '>') : NULL;
	if(!b)
		return http_respond_text(c, r, 400, "no Lock-Token");
	std::string token(a + 1, b - a - 1);
	if(!lock_release(r.path, token.c_str()))
		return http_respond_text(c, r, 409, "no such lock on this resource");
	return http_respond(c, r, 204, NULL, NULL, NULL, 0);
}

// ---- dispatch ----

void (*dav_restart_hook)(void);

static const char ALLOW[] = "Allow: OPTIONS, GET, HEAD, PUT, DELETE, PROPFIND, PROPPATCH, MKCOL, COPY, MOVE, LOCK, UNLOCK\r\n";

bool
dav_handle(Conn &c, Request &r)
{
	bool stale;
	if(!auth_check(r.method, r.header("Authorization"), &stale)){
		char challenge[512];
		auth_challenge(challenge, sizeof(challenge), stale, r.header("User-Agent"));
		static const char text[] = "401 Unauthorized\nlog in with the login and password set on the console\n";
		return http_respond(c, r, 401, challenge, "text/plain; charset=utf-8", text, sizeof(text) - 1) && r.keepAlive;
	}
	server_progress(c.slot, r.method, r.path, 0, r.hasLength ? r.length : 0);
	const char *m = r.method;
	bool ok;
	if((strcmp(m, "PUT") == 0 || strcmp(m, "DELETE") == 0 || strcmp(m, "MKCOL") == 0 ||
	    strcmp(m, "PROPPATCH") == 0 || strcmp(m, "COPY") == 0 || strcmp(m, "MOVE") == 0 ||
	    strcmp(m, "LOCK") == 0 || strcmp(m, "UNLOCK") == 0) && !writable_path(r.path)){
		server_event(EV_FORBIDDEN, c.peer);
		return http_respond_text(c, r, 403, "this build may only write inside its own directory") && r.keepAlive;
	}
	if(strcmp(m, "POST") == 0 && strcmp(r.path, "_webdav/restart") == 0 && dav_restart_hook){
		http_respond_text(c, r, 200, "restarting");
		server_event(EV_RESTART, c.peer);
		dav_restart_hook();
		return false;
	}
	if(strcmp(m, "OPTIONS") == 0){
		static const char extra[] = "DAV: 1, 2\r\nMS-Author-Via: DAV\r\nAccept-Ranges: bytes\r\n";
		std::string all = std::string(extra) + ALLOW;
		ok = http_respond(c, r, 200, all.c_str(), NULL, NULL, 0);
	}else if(strcmp(m, "GET") == 0 || strcmp(m, "HEAD") == 0)
		ok = do_get(c, r);
	else if(strcmp(m, "PUT") == 0)
		ok = do_put(c, r);
	else if(strcmp(m, "PROPFIND") == 0)
		ok = do_propfind(c, r);
	else if(strcmp(m, "PROPPATCH") == 0)
		ok = do_proppatch(c, r);
	else if(strcmp(m, "DELETE") == 0)
		ok = do_delete(c, r);
	else if(strcmp(m, "MKCOL") == 0)
		ok = do_mkcol(c, r);
	else if(strcmp(m, "COPY") == 0)
		ok = do_copy_move(c, r, false);
	else if(strcmp(m, "MOVE") == 0)
		ok = do_copy_move(c, r, true);
	else if(strcmp(m, "LOCK") == 0)
		ok = do_lock(c, r);
	else if(strcmp(m, "UNLOCK") == 0)
		ok = do_unlock(c, r);
	else
		ok = http_respond(c, r, 405, ALLOW, NULL, NULL, 0);
	return ok && r.keepAlive;
}
