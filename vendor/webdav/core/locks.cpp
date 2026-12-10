#include "locks.h"
#include "md5.h"
#include "sys.h"
#include "util.h"
#include <string.h>
#include <vector>

struct Lock {
	std::string token, path, owner;
	bool exclusive, deep;
	int timeout;
	double expires;
};

static Mutex *lockMutex;
static std::vector<Lock> locks;
static unsigned tokenCounter;

void
locks_init(void)
{
	lockMutex = mutex_new();
}

static void
purge(void)
{
	double now = time_seconds();
	for(size_t i = locks.size(); i-- > 0;)
		if(locks[i].expires < now)
			locks.erase(locks.begin() + i);
}

// Lock l covers path: on it, or on an ancestor with depth infinity.
static bool
covers(const Lock &l, const char *path)
{
	return l.path == path || (l.deep && path_within(path, l.path.c_str()));
}

bool
lock_create(const char *path, bool exclusive, bool deep, const std::string &owner, int timeout, std::string &token)
{
	Locked hold(lockMutex);
	purge();
	for(size_t i = 0; i < locks.size(); i++){
		const Lock &l = locks[i];
		bool overlap = covers(l, path) || (deep && path_within(l.path.c_str(), path));
		if(overlap && (exclusive || l.exclusive))
			return false;
	}
	char seed[128], hex[33];
	snprintf(seed, sizeof(seed), "%s|%f|%u|%lld", path, time_seconds(), ++tokenCounter, time_unix());
	md5_hex_of(seed, hex);
	char t[80];
	snprintf(t, sizeof(t), "opaquelocktoken:%.8s-%.4s-%.4s-%.4s-%.12s", hex, hex + 8, hex + 12, hex + 16, hex + 20);
	Lock l;
	l.token = t;
	l.path = path;
	l.owner = owner;
	l.exclusive = exclusive;
	l.deep = deep;
	l.timeout = timeout;
	l.expires = time_seconds() + timeout;
	locks.push_back(l);
	token = t;
	return true;
}

bool
lock_refresh(const char *path, const char *token, int timeout)
{
	Locked hold(lockMutex);
	purge();
	for(size_t i = 0; i < locks.size(); i++)
		if(locks[i].token == token && covers(locks[i], path)){
			locks[i].timeout = timeout;
			locks[i].expires = time_seconds() + timeout;
			return true;
		}
	return false;
}

bool
lock_release(const char *path, const char *token)
{
	Locked hold(lockMutex);
	purge();
	for(size_t i = 0; i < locks.size(); i++)
		if(locks[i].token == token && covers(locks[i], path)){
			locks.erase(locks.begin() + i);
			return true;
		}
	return false;
}

void
lock_drop_tree(const char *path)
{
	Locked hold(lockMutex);
	for(size_t i = locks.size(); i-- > 0;)
		if(path_within(locks[i].path.c_str(), path))
			locks.erase(locks.begin() + i);
}

bool
lock_allows(const char *path, bool deep, const std::string &submitted)
{
	Locked hold(lockMutex);
	purge();
	for(size_t i = 0; i < locks.size(); i++){
		const Lock &l = locks[i];
		bool inWay = covers(l, path) || (deep && path_within(l.path.c_str(), path));
		if(inWay && submitted.find("<" + l.token + ">") == std::string::npos)
			return false;
	}
	return true;
}

bool
lock_is_token_of(const char *path, const std::string &token)
{
	Locked hold(lockMutex);
	purge();
	for(size_t i = 0; i < locks.size(); i++)
		if(locks[i].token == token && covers(locks[i], path))
			return true;
	return false;
}

static std::string
active_lock(const Lock &l)
{
	char timeout[32];
	snprintf(timeout, sizeof(timeout), "Second-%d", l.timeout);
	std::string s = "<D:activelock><D:locktype><D:write/></D:locktype><D:lockscope>";
	s += l.exclusive ? "<D:exclusive/>" : "<D:shared/>";
	s += "</D:lockscope><D:depth>";
	s += l.deep ? "infinity" : "0";
	s += "</D:depth>";
	if(!l.owner.empty())
		s += "<D:owner>" + l.owner + "</D:owner>";
	s += "<D:timeout>" + std::string(timeout) + "</D:timeout>";
	s += "<D:locktoken><D:href>" + l.token + "</D:href></D:locktoken>";
	s += "<D:lockroot><D:href>" + path_to_href(l.path.c_str(), false) + "</D:href></D:lockroot>";
	s += "</D:activelock>";
	return s;
}

std::string
lock_discovery(const char *path)
{
	Locked hold(lockMutex);
	purge();
	std::string s;
	for(size_t i = 0; i < locks.size(); i++)
		if(covers(locks[i], path))
			s += active_lock(locks[i]);
	return s;
}

std::string
lock_describe(const char *token, const char *path)
{
	Locked hold(lockMutex);
	for(size_t i = 0; i < locks.size(); i++)
		if(locks[i].token == token && covers(locks[i], path))
			return active_lock(locks[i]);
	return "";
}
