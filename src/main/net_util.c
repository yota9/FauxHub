#include "net_util.h"
#include <ctype.h>
#include <string.h>

// The packet format follows the ESP-IDF example http_server/captive_portal. The parser is written anew:
// the example does not check label lengths from the packet, so it can read past the end.
size_t net_dns_reply(const uint8_t *q, size_t n, uint32_t ip, uint8_t *out, size_t cap)
{
    if (n < 12 || (q[2] & 0xF8) || q[4] != 0 || q[5] != 1) return 0;   // an ordinary query with one question
    size_t p = 12;
    while (p < n && q[p]) {
        if (q[p] > 63) return 0;
        p += q[p] + 1;
    }
    size_t end = p + 5;                                    // zero label, type, class
    if (p >= n || end > n) return 0;
    bool a = q[p + 1] == 0 && q[p + 2] == 1 && q[p + 3] == 0 && q[p + 4] == 1;
    size_t len = end + (a ? 16 : 0);
    if (len > cap) return 0;
    memcpy(out, q, end);
    out[2] = 0x84 | (q[2] & 1);                            // response, authoritative, RD copied from the query
    out[3] = 0;
    memset(out + 6, 0, 6);
    if (a) {
        static const uint8_t rr[12] = { 0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4 };   // TTL 30 s
        out[7] = 1;
        memcpy(out + end, rr, 12);
        memcpy(out + end + 12, &ip, 4);
    }
    return len;
}

bool net_code_ok(const char *want, const char *got)
{
    size_t n = strlen(want);
    if (!n || strlen(got) != n) return false;
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= want[i] ^ got[i];
    return d == 0;
}

bool net_creds_ok(const char *ssid, const char *pass)
{
    size_t s = strlen(ssid), p = strlen(pass);
    if (s < 1 || s > 32) return false;
    if (p == 64) {
        for (size_t i = 0; i < p; i++) if (!isxdigit((unsigned char)pass[i])) return false;
        return true;
    }
    return p == 0 || (p >= 8 && p <= 63);
}
