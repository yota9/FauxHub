#include "iron_parse.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void iron_clean(char *s)
{
    char *d = s;
    while (*s) {
        if (*s != 0x1b) { *d++ = *s++; continue; }
        s++;
        if (*s == '[') {                                   // ESC [ parameters, ends with @..~
            s++;
            while (*s && ((*s >= '0' && *s <= '9') || *s == ';' || *s == '?')) s++;
            while (*s >= ' ' && *s <= '/') s++;
            if (*s >= '@' && *s <= '~') s++;
        } else if (*s) {
            s++;                                           // ESC and one character
        }
    }
    *d = 0;
}

static bool field(const char *line, size_t len, const char *key, const char **val, size_t *vlen)
{
    size_t k = strlen(key);
    if (len < k || strncmp(line, key, k)) return false;
    const char *v = line + k, *e = line + len;
    while (v < e && isspace((unsigned char)*v)) v++;
    *val = v; *vlen = e - v;
    return true;
}

static void copy(char *dst, size_t cap, const char *v, size_t n)
{
    if (n >= cap) n = cap - 1;
    memcpy(dst, v, n); dst[n] = 0;
}

static bool temp(const char *v, size_t n, float *t, char *unit)
{
    char b[24]; char *end;
    copy(b, sizeof b, v, n);
    float f = strtof(b, &end);
    if (end == b) return false;
    while (*end == ' ') end++;
    if (*end == 'C' || *end == 'F') *unit = *end;
    *t = f;
    return true;
}

int iron_parse_heater(const char *txt, heater_info_t *o)
{
    memset(o, 0, sizeof *o);
    o->unit = '?';
    int n = 0;
    bool delivered = false;
    while (*txt) {
        const char *e = txt + strcspn(txt, "\r\n");
        const char *l = txt;
        while (l < e && isspace((unsigned char)*l)) l++;
        const char *r = e;
        while (r > l && isspace((unsigned char)r[-1])) r--;
        size_t len = r - l, vl; const char *v;
        // Compared from the start of the line, so "buck state:" is not mistaken for "state:"
        if (field(l, len, "current thermocouple temp:", &v, &vl)) { o->have_temp = temp(v, vl, &o->temp, &o->unit); n += o->have_temp; }
        else if (field(l, len, "current raw temp:", &v, &vl)) { char u; n += temp(v, vl, &o->raw, &u); }
        else if (field(l, len, "current filtered temp:", &v, &vl)) { char u; o->have_filt = temp(v, vl, &o->filt, &u); n += o->have_filt; }
        else if (field(l, len, "delta_C:", &v, &vl)) { char u; n += temp(v, vl, &o->delta, &u); }
        else if (field(l, len, "pid output desired W:", &v, &vl)) { float w; char u; if (temp(v, vl, &w, &u) && !delivered) { o->watts = (int)(w + 0.5f); n++; } }
        // What the iron asked for, limited to what the supply can give. Not in iFixit's docs, seen on a real iron
        else if (field(l, len, "pid output delivered W:", &v, &vl)) { float w; char u; if (temp(v, vl, &w, &u)) { o->watts = (int)(w + 0.5f); delivered = true; n++; } }
        else if (field(l, len, "setpoint temp:", &v, &vl)) { o->have_set = temp(v, vl, &o->setpoint, &o->unit); n += o->have_set; }
        else if (field(l, len, "active temp:", &v, &vl)) { o->have_active = temp(v, vl, &o->active, &o->unit); n += o->have_active; }
        else if (field(l, len, "idle temp:", &v, &vl)) { char u; o->have_idle = temp(v, vl, &o->idle, &u); n += o->have_idle; }
        else if (field(l, len, "tip installed?:", &v, &vl)) { copy(o->tip, sizeof o->tip, v, vl); n++; }
        else if (field(l, len, "switch on?:", &v, &vl)) { copy(o->sw, sizeof o->sw, v, vl); n++; }
        else if (field(l, len, "state:", &v, &vl)) { copy(o->state, sizeof o->state, v, vl); n++; }
        txt = e + strspn(e, "\r\n");
    }
    return n;
}

bool iron_parse_vbus(const char *txt, int *mv, int *ma)
{
    for (const char *p = strstr(txt, "Port"); p; p = strstr(p + 4, "Port")) {
        int port;
        if (sscanf(p, "Port%d: %dmV @ %dmA", &port, mv, ma) == 3) return true;
    }
    return false;
}
