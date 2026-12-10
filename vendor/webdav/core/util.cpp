#include "util.h"
#include "events.h"
#include <string.h>
#include <stdio.h>
#include <ctype.h>

static int
hex_value(char c)
{
	if(c >= '0' && c <= '9') return c - '0';
	if(c >= 'a' && c <= 'f') return c - 'a' + 10;
	if(c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

bool
url_to_path(const char *target, char *path, int size)
{
	const char *p = strstr(target, "://");
	if(p){
		p = strchr(p + 3, '/');
		if(!p)
			p = "/";
	}else
		p = target;
	if(strchr(p, '#'))	// clients never send a fragment; a target with one is not what it seems
		return false;
	const char *end = p + strcspn(p, "?");
	int n = 0;
	int compStart = 0;
	for(;; p++){
		char c;
		bool atEnd = p >= end;
		if(atEnd)
			c = '/';
		else if(*p == '%'){
			int hi = hex_value(p[1]), lo = hi < 0 ? -1 : hex_value(p[2]);
			if(lo < 0)
				return false;
			c = (char)(hi << 4 | lo);
			p += 2;
			if(c == '/' || c == '\\' || c == '\0')	// an encoded separator would escape the name
				return false;
		}else
			c = *p;
		if(c == '\\')
			return false;
		if(c == '/'){
			int len = n - compStart;
			if(len == 0 || (len == 1 && path[compStart] == '.')){
				n = compStart;	// empty or "." component
			}else if(len == 2 && path[compStart] == '.' && path[compStart + 1] == '.')
				return false;
			else{
				if(n >= size - 1)
					return false;
				path[n++] = '/';
				compStart = n;
			}
			if(atEnd)
				break;
			continue;
		}
		if(n >= size - 2)
			return false;
		path[n++] = c;
	}
	if(n > 0 && path[n - 1] == '/')
		n--;
	path[n] = '\0';
	return true;
}

std::string
path_to_href(const char *path, bool collection)
{
	static const char *hex = "0123456789ABCDEF";
	std::string s = "/";
	for(const unsigned char *p = (const unsigned char*)path; *p; p++){
		if(isalnum(*p) || strchr("/-._~!$'()*+,;=:@", *p))
			s += (char)*p;
		else{
			s += '%';
			s += hex[*p >> 4];
			s += hex[*p & 15];
		}
	}
	if(collection && s.size() > 1)
		s += '/';
	return s;
}

const char *
path_leaf(const char *path)
{
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

void
path_parent(const char *path, char *parent, int size)
{
	str_copy(parent, size, path);
	char *slash = strrchr(parent, '/');
	if(slash)
		*slash = '\0';
	else
		parent[0] = '\0';
}

void
path_join(char *out, int size, const char *dir, const char *name)
{
	if(dir[0])
		snprintf(out, size, "%s/%s", dir, name);
	else
		str_copy(out, size, name);
}

bool
path_within(const char *path, const char *root)
{
	size_t n = strlen(root);
	if(n == 0)
		return true;
	return strncmp(path, root, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

int
fatx_name_problem(const char *name)
{
	size_t len = strlen(name);
	if(len == 0 || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
		return EV_NAME_EMPTY;
	for(const unsigned char *p = (const unsigned char*)name; *p; p++){
		if(*p >= 0x80)
			return EV_NAME_NONLATIN;
		if(!isalnum(*p) && !strchr(" !#$%&'()-.@[]^_`{}~", *p))
			return EV_NAME_CHARS;
	}
	if(len > FATX_MAX_NAME)
		return EV_NAME_LONG;
	return EV_NONE;
}

// Days since 1970-01-01 of a civil date, and back (Howard Hinnant's algorithms): no gmtime/timegm,
// which differ between the console's CRT and Linux.
static s64
days_from_civil(int y, int m, int d)
{
	y -= m <= 2;
	s64 era = (y >= 0 ? y : y - 399) / 400;
	int yoe = (int)(y - era * 400);
	int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static void
civil_from_days(s64 z, int &y, int &m, int &d)
{
	z += 719468;
	s64 era = (z >= 0 ? z : z - 146096) / 146097;
	int doe = (int)(z - era * 146097);
	int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	int mp = (5 * doy + 2) / 153;
	d = doy - (153 * mp + 2) / 5 + 1;
	m = mp + (mp < 10 ? 3 : -9);
	y = (int)(yoe + era * 400 + (m <= 2));
}

static const char *monthNames[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
static const char *dayNames[] = { "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed" };	// 1970-01-01 was a Thursday

static void
split_time(s64 t, int &y, int &mo, int &d, int &h, int &mi, int &s, int &wd)
{
	s64 days = t >= 0 ? t / 86400 : (t - 86399) / 86400;
	int secs = (int)(t - days * 86400);
	civil_from_days(days, y, mo, d);
	h = secs / 3600;
	mi = secs / 60 % 60;
	s = secs % 60;
	wd = (int)(((days % 7) + 7) % 7);
}

void
http_date(s64 t, char out[32])
{
	int y, mo, d, h, mi, s, wd;
	split_time(t, y, mo, d, h, mi, s, wd);
	snprintf(out, 32, "%s, %02d %s %04d %02d:%02d:%02d GMT", dayNames[wd], d, monthNames[mo - 1], y, h, mi, s);
}

void
iso_date(s64 t, char out[32])
{
	int y, mo, d, h, mi, s, wd;
	split_time(t, y, mo, d, h, mi, s, wd);
	snprintf(out, 32, "%04d-%02d-%02dT%02d:%02d:%02dZ", y, mo, d, h, mi, s);
}

bool
parse_http_date(const char *s, s64 *t)
{
	const char *comma = strchr(s, ',');
	if(comma)
		s = comma + 1;
	int d, y, h, mi, sec;
	char mon[4];
	if(sscanf(s, " %d %3s %d %d:%d:%d", &d, mon, &y, &h, &mi, &sec) != 6)
		return false;
	for(int m = 0; m < 12; m++)
		if(str_ieq(mon, monthNames[m])){
			*t = days_from_civil(y, m + 1, d) * 86400 + h * 3600 + mi * 60 + sec;
			return true;
		}
	return false;
}

bool
str_ieq(const char *a, const char *b)
{
	for(; *a && *b; a++, b++)
		if(tolower((unsigned char)*a) != tolower((unsigned char)*b))
			return false;
	return *a == *b;
}

bool
str_istarts(const char *s, const char *prefix)
{
	for(; *prefix; s++, prefix++)
		if(tolower((unsigned char)*s) != tolower((unsigned char)*prefix))
			return false;
	return true;
}

std::string
xml_escape(const char *s)
{
	std::string out;
	for(; *s; s++)
		switch(*s){
		case '&': out += "&amp;"; break;
		case '<': out += "&lt;"; break;
		case '>': out += "&gt;"; break;
		case '"': out += "&quot;"; break;
		default: out += *s;
		}
	return out;
}

void
str_copy(char *dst, int size, const char *src)
{
	if(size <= 0)
		return;
	int n = (int)strlen(src);
	if(n > size - 1)
		n = size - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}
