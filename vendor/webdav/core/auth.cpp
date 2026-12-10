#include "auth.h"
#include "md5.h"
#include "sys.h"
#include "util.h"
#include <string.h>
#include <stdlib.h>

static const char REALM[] = "Xbox 360";
static const int NONCE_LIFETIME = 3600;	// seconds; then the client is told "stale" and retries

static Mutex *authMutex;
static char user[64], password[64], secret[33];

void
auth_init(void)
{
	authMutex = mutex_new();
	char seed[64];
	snprintf(seed, sizeof(seed), "%f %lld %p", time_seconds(), time_unix(), (void*)&authMutex);
	md5_hex_of(seed, secret);
}

void
auth_set(const char *u, const char *p)
{
	Locked hold(authMutex);
	str_copy(user, sizeof(user), u);
	str_copy(password, sizeof(password), p);
}

bool
auth_enabled(void)
{
	Locked hold(authMutex);
	return password[0] != '\0';
}

// A nonce is its issue time and a hash of that time with the server's secret, so the server can
// check it without remembering it.
static void
make_nonce(s64 t, char out[48])
{
	char in[64], hash[33];
	snprintf(in, sizeof(in), "%lld:%s", t, secret);
	md5_hex_of(in, hash);
	snprintf(out, 48, "%llx-%.16s", t, hash);
}

static bool
nonce_valid(const char *nonce, bool *expired)
{
	char *end;
	s64 t = (s64)strtoull(nonce, &end, 16);
	char expect[48];
	make_nonce(t, expect);
	if(strcmp(expect, nonce) != 0)
		return false;
	*expired = time_unix() - t > NONCE_LIFETIME;
	return true;
}

// The value of key in a Digest header ("key=value" or key="value"), unquoted.
static bool
digest_param(const char *h, const char *key, char *out, int size)
{
	size_t klen = strlen(key);
	for(const char *p = h; (p = strstr(p, key)) != NULL; p += klen){
		bool startsWord = p == h || p[-1] == ' ' || p[-1] == ',' || p[-1] == '\t';
		const char *v = p + klen;
		while(*v == ' ')
			v++;
		if(!startsWord || *v != '=')
			continue;
		v++;
		while(*v == ' ')
			v++;
		int n = 0;
		if(*v == '"'){
			for(v++; *v && *v != '"' && n < size - 1; v++){
				if(*v == '\\' && v[1])
					v++;
				out[n++] = *v;
			}
		}else
			for(; *v && *v != ',' && *v != ' ' && n < size - 1; v++)
				out[n++] = *v;
		out[n] = '\0';
		return true;
	}
	return false;
}

static bool
base64_decode(const char *in, char *out, int size)
{
	static const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	unsigned bits = 0;
	int nbits = 0, n = 0;
	for(; *in && *in != '='; in++){
		const char *p = strchr(alphabet, *in);
		if(!p || !*in)
			return false;
		bits = bits << 6 | (unsigned)(p - alphabet);
		nbits += 6;
		if(nbits >= 8){
			nbits -= 8;
			if(n >= size - 1)
				return false;
			out[n++] = (char)(bits >> nbits & 0xFF);
		}
	}
	out[n] = '\0';
	return true;
}

bool
auth_check(const char *method, const char *h, bool *stale)
{
	*stale = false;
	char u[64], p[64];
	{
		Locked hold(authMutex);
		if(!password[0])
			return true;
		strcpy(u, user);
		strcpy(p, password);
	}
	if(!h)
		return false;
	while(*h == ' ')
		h++;
	if(str_istarts(h, "Basic ")){
		char decoded[160], expect[140];
		snprintf(expect, sizeof(expect), "%s:%s", u, p);
		return base64_decode(h + 6, decoded, sizeof(decoded)) && strcmp(decoded, expect) == 0;
	}
	if(!str_istarts(h, "Digest "))
		return false;
	h += 7;
	char username[128], realm[64], nonce[64], uri[2048], response[64], qop[16] = "", nc[16] = "", cnonce[128] = "";
	if(!digest_param(h, "username", username, sizeof(username)) || !digest_param(h, "realm", realm, sizeof(realm)) ||
	   !digest_param(h, "nonce", nonce, sizeof(nonce)) || !digest_param(h, "uri", uri, sizeof(uri)) ||
	   !digest_param(h, "response", response, sizeof(response)))
		return false;
	digest_param(h, "qop", qop, sizeof(qop));
	digest_param(h, "nc", nc, sizeof(nc));
	digest_param(h, "cnonce", cnonce, sizeof(cnonce));
	// Windows may send the login as "DOMAIN\\user"; the console has no domains.
	const char *name = strrchr(username, '\\') ? strrchr(username, '\\') + 1 : username;
	if(strcmp(name, u) != 0 || strcmp(realm, REALM) != 0)
		return false;
	bool expired;
	if(!nonce_valid(nonce, &expired))
		return false;
	char a1[256], ha1[33], a2[2100], ha2[33], expect[33];
	snprintf(a1, sizeof(a1), "%s:%s:%s", username, REALM, p);
	md5_hex_of(a1, ha1);
	snprintf(a2, sizeof(a2), "%s:%s", method, uri);
	md5_hex_of(a2, ha2);
	std::string all;
	if(qop[0]){
		all = std::string(ha1) + ":" + nonce + ":" + nc + ":" + cnonce + ":" + qop + ":" + ha2;
	}else
		all = std::string(ha1) + ":" + nonce + ":" + ha2;
	md5_hex_of(all.c_str(), expect);
	if(!str_ieq(expect, response))
		return false;
	if(expired){
		*stale = true;
		return false;
	}
	return true;
}

void
auth_challenge(char *out, int size, bool stale, const char *userAgent)
{
	// Windows' WebDAV client (Explorer, net use, Office through it) knows no Digest and gives up
	// silently when a Digest challenge is offered, even beside Basic: it gets Basic alone. It sends
	// Basic over plain HTTP once BasicAuthLevel is 2 (the .reg file that comes with the package).
	if(userAgent && strstr(userAgent, "Microsoft-WebDAV-MiniRedir")){
		snprintf(out, size, "WWW-Authenticate: Basic realm=\"%s\"\r\n", REALM);
		return;
	}
	char nonce[48];
	make_nonce(time_unix(), nonce);
	snprintf(out, size,
		"WWW-Authenticate: Digest realm=\"%s\", qop=\"auth\", nonce=\"%s\", algorithm=MD5%s\r\n"
		"WWW-Authenticate: Basic realm=\"%s\", charset=\"UTF-8\"\r\n",
		REALM, nonce, stale ? ", stale=TRUE" : "", REALM);
}
