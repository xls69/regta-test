#pragma once
#include "sys.h"

// What the status screen tells the owner: refusals and failures, as a kind and its details rather than
// a sentence, so the screen can say it in the dashboard's language. The log gets the English text.

enum EventKind {
	EV_NONE = -1,
	// A new name the console's drives cannot hold (util.h fatx_name_problem).
	EV_NAME_EMPTY, EV_NAME_NONLATIN, EV_NAME_CHARS, EV_NAME_LONG, EV_PATH_LONG,
	EV_TOO_BIG,	// a: the file's size
	EV_NO_SPACE,	// a: free bytes, b: needed
	EV_CREATE_FAILED, EV_UPLOAD_FAILED, EV_RENAME_FAILED, EV_DELETE_FAILED, EV_COPY_FAILED, EV_MOVE_FAILED,	// err
	EV_UPLOAD_BROKE,	// a: bytes received
	EV_RESTART,	// name: who asked
	EV_FORBIDDEN,	// name: who tried; a write outside dav_write_root
	// The app's own.
	EV_KEYBOARD,	// a: the error code
	EV_CRED_CHARS, EV_LOGIN_EMPTY, EV_SAVE_FAILED,
	EV_PORT,	// a: the port
	EV_COUNT
};

struct ServerEvent {
	EventKind kind;
	char name[64];	// a file name (UTF-8) or a client's address
	u64 a, b;
	int err;	// an FsResult
	s64 when;	// time_unix()
};

void server_event(EventKind kind, const char *name = "", u64 a = 0, u64 b = 0, int err = 0);
int server_events(ServerEvent *out, int max);	// the latest, oldest first

// A template's tokens: {n} the name, {a} {b} as sizes ("1.2 GB"), {A} a as a plain number, {e} the
// error's text. English ones below; the screen brings its own per language.
const char *event_template_en(EventKind kind);
const char *fs_error_en(int err);
void event_format(const ServerEvent &e, const char *tmpl, const char *errText, char *out, int size);
void size_text(u64 n, char *out, int size);	// "734 KB", "12.5 MB", "2.55 GB"
