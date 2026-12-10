#pragma once
#include "sys.h"
#include <string>

// Small helpers of the server core.

// A request target to a server path: percent-decoded, '/'-separated, no leading or trailing '/', no
// empty, "." or ".." components ("Hdd1/Games/x"). An absolute URI (Destination header) loses its
// scheme and host first. False for a malformed target or a ".." component.
bool url_to_path(const char *target, char *path, int size);
// A server path as an href: "/" + percent-encoded path (+ "/" for a collection).
std::string path_to_href(const char *path, bool collection);

const char *path_leaf(const char *path);	// the last component
void path_parent(const char *path, char *parent, int size);
void path_join(char *out, int size, const char *dir, const char *name);
bool path_within(const char *path, const char *root);	// path is root or below it

// Why the console's FAT-style drives (FATX) cannot hold a name (an EV_NAME_* event kind), or EV_NONE
// when they can: at most 42 characters of letters, digits, space and !#$%&'()-.@[]^_`{}~ - so no
// Cyrillic, no ':' and the like.
int fatx_name_problem(const char *name);
enum { FATX_MAX_NAME = 42, FATX_MAX_PATH = 240 };
const u64 FATX_MAX_FILE = 0xFFFFFFFFull;	// 4 GB - 1

void http_date(s64 t, char out[32]);	// "Sun, 06 Nov 1994 08:49:37 GMT"
void iso_date(s64 t, char out[32]);	// "1994-11-06T08:49:37Z"
bool parse_http_date(const char *s, s64 *t);	// RFC 1123, as clients send in Win32 properties

bool str_ieq(const char *a, const char *b);
bool str_istarts(const char *s, const char *prefix);
std::string xml_escape(const char *s);
void str_copy(char *dst, int size, const char *src);	// always terminated, truncates
