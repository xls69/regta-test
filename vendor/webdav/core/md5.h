#pragma once
// MD5 (RFC 1321), for HTTP Digest authentication only.

struct Md5 {
	unsigned state[4];
	unsigned long long bytes;
	unsigned char block[64];
};
void md5_init(Md5 &m);
void md5_update(Md5 &m, const void *data, unsigned long len);
void md5_hex(Md5 &m, char out[33]);	// finishes; lower-case hex
void md5_hex_of(const char *s, char out[33]);
