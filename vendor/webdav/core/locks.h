#pragma once
#include <string>

// WebDAV write locks (RFC 4918), held in memory: Windows Explorer and Office lock a file before
// writing it. Locks die with the server.

enum { LOCK_MAX_TIMEOUT = 3600 };

void locks_init(void);
// Creates a lock; false when an existing lock conflicts. token receives "opaquelocktoken:...".
bool lock_create(const char *path, bool exclusive, bool deep, const std::string &owner, int timeout, std::string &token);
bool lock_refresh(const char *path, const char *token, int timeout);	// false: no such lock on path
bool lock_release(const char *path, const char *token);
void lock_drop_tree(const char *path);	// the resource and everything below it went away
// Whether a request that changes path (and, when deep, everything below it) may go ahead: every lock
// in the way must have its token among `submitted` (the tokens of the If header).
bool lock_allows(const char *path, bool deep, const std::string &submitted);
bool lock_is_token_of(const char *path, const std::string &token);	// token locks path (directly or from above)
std::string lock_discovery(const char *path);	// the <D:lockdiscovery> content
std::string lock_describe(const char *token, const char *path);	// one <D:activelock> for a LOCK response
