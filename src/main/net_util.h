#pragma once
// Parsing of what arrives from the network. Independent of ESP-IDF, so it can be tested on a PC.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Reply to a DNS query: any type A name leads to ip (network byte order).
// Returns the length of the reply, 0 if no reply is needed.
size_t net_dns_reply(const uint8_t *q, size_t n, uint32_t ip, uint8_t *out, size_t cap);
// Constant-time comparison of the code
bool   net_code_ok(const char *want, const char *got);
// Network name 1-32 bytes. Password: empty, 8-63 characters or 64 hexadecimal digits.
bool   net_creds_ok(const char *ssid, const char *pass);
