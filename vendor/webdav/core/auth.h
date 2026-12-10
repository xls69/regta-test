#pragma once

// Who may use the server: one login and password, checked with HTTP Digest or Basic. Windows'
// WebDAV client knows only Basic (see auth_challenge); some Android and Linux clients too. An empty
// password lets everybody in.

void auth_init(void);
void auth_set(const char *user, const char *password);
bool auth_enabled(void);
// The Authorization header of a request (NULL when absent) against the credentials. stale: the
// digest was right but its nonce expired, so the client may retry without asking the user.
bool auth_check(const char *method, const char *authorization, bool *stale);
// The WWW-Authenticate header lines for a 401, for the client that sent userAgent (may be NULL).
void auth_challenge(char *out, int size, bool stale, const char *userAgent);
