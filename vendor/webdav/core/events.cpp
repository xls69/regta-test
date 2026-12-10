#include "events.h"
#include "fs.h"
#include "util.h"
#include <string.h>

const char *
event_template_en(EventKind kind)
{
	switch(kind){
	case EV_NAME_EMPTY: return "\"{n}\" refused: an empty name";
	case EV_NAME_NONLATIN: return "\"{n}\" refused: only Latin letters, digits and simple symbols fit on a console drive";
	case EV_NAME_CHARS: return "\"{n}\" refused: console drives cannot hold \\ / : * ? \" < > | + , ; = and the like";
	case EV_NAME_LONG: return "\"{n}\" refused: longer than 42 characters, the limit of console drives";
	case EV_PATH_LONG: return "\"{n}\" refused: its path is longer than 240 characters, the limit of console drives";
	case EV_TOO_BIG: return "\"{n}\" refused: {a}, over the 4 GB a console drive holds in one file";
	case EV_NO_SPACE: return "\"{n}\" refused: the drive has {a} free, the file needs {b}";
	case EV_CREATE_FAILED: return "upload of \"{n}\": cannot create the file: {e}";
	case EV_UPLOAD_FAILED: return "upload of \"{n}\" failed: {e}";
	case EV_RENAME_FAILED: return "upload of \"{n}\": the finished file could not take its name: {e}";
	case EV_DELETE_FAILED: return "delete of \"{n}\" failed: {e}";
	case EV_COPY_FAILED: return "copy of \"{n}\" failed: {e}";
	case EV_MOVE_FAILED: return "move of \"{n}\" failed: {e}";
	case EV_UPLOAD_BROKE: return "upload of \"{n}\" broke off after {a}; nothing was kept";
	case EV_RESTART: return "restart asked by {n}";
	case EV_FORBIDDEN: return "{n} tried to write outside this build's own directory";
	case EV_KEYBOARD: return "the keyboard did not open (error {A})";
	case EV_CRED_CHARS: return "only Latin letters, digits and symbols, no spaces: nothing changed";
	case EV_LOGIN_EMPTY: return "the login cannot be empty: nothing changed";
	case EV_SAVE_FAILED: return "could not save webdav.ini: the change lasts until the app closes";
	case EV_PORT: return "the server could not open port {A}";
	default: return "?";
	}
}

const char *
fs_error_en(int err)
{
	switch(err){
	case FS_OK: return "ok";
	case FS_NOT_FOUND: return "not found";
	case FS_EXISTS: return "already exists";
	case FS_DENIED: return "access denied";
	case FS_FULL: return "the drive is full";
	case FS_NOT_EMPTY: return "the folder is not empty";
	case FS_BAD_NAME: return "the drive cannot hold this name";
	default: return "drive error";
	}
}

void
size_text(u64 n, char *out, int size)
{
	if(n >= 1000000000ull)
		snprintf(out, size, "%.2f GB", n / 1e9);
	else if(n >= 1000000)
		snprintf(out, size, "%.1f MB", n / 1e6);
	else
		snprintf(out, size, "%llu KB", (n + 999) / 1000);
}

void
event_format(const ServerEvent &e, const char *tmpl, const char *errText, char *out, int size)
{
	int n = 0;
	for(const char *p = tmpl; *p && n < size - 1; p++){
		char piece[96];
		const char *add = NULL;
		if(p[0] == '{' && p[1] && p[2] == '}'){
			switch(p[1]){
			case 'n': add = e.name; break;
			case 'a': size_text(e.a, piece, sizeof(piece)); add = piece; break;
			case 'b': size_text(e.b, piece, sizeof(piece)); add = piece; break;
			case 'A': snprintf(piece, sizeof(piece), "%llu", e.a); add = piece; break;
			case 'e': add = errText; break;
			}
		}
		if(add){
			int len = (int)strlen(add);
			if(len > size - 1 - n)
				len = size - 1 - n;
			memcpy(out + n, add, len);
			n += len;
			p += 2;
		}else
			out[n++] = *p;
	}
	out[n] = '\0';
}
