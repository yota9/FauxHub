#include "menu.h"
#include <stdio.h>
#include <string.h>

#define SAVE_MS   10000                 // the iron should not take longer to reply
#define OK_MS     900
#define FAIL_MS   2500
#define ROWS      3                     // rows on the screen

// Limits: iFixit/FixHub, contributions/ifixit-iron-offline.html. Idle 125-390 °F, timers 1-60 s.
// The offset there is ±36 °F, that is a difference of ±20 °C.
typedef struct { int min, max, step; bool off; } range_t;
static const char *const names[MI_COUNT] = {
    [MI_IDLE_TEMP] = "Idle temp", [MI_IDLE_AFTER] = "Idle after", [MI_SLEEP_AFTER] = "Sleep after", [MI_OFFSET] = "Temp offset",
    [MI_UNITS] = "Units", [MI_STEP] = "Knob step", [MI_BRIGHT] = "Brightness", [MI_WIFI] = "Wi-Fi", [MI_INFO] = "Info",
};
static const range_t *range(int i, bool f)
{
    static const range_t c[MI_VALUES] = {
        [MI_IDLE_TEMP]   = {  50, 200, 5, false },
        [MI_IDLE_AFTER]  = {   5,  60, 5, true  },
        [MI_SLEEP_AFTER] = {   5,  60, 5, false },             // sleep cannot be turned off: a forgotten tip would stay hot
        [MI_OFFSET]      = { -20,  20, 1, false },
        [MI_UNITS]       = {   0,   1, 1, false },
        [MI_STEP]        = {   0,   2, 1, false },
        [MI_BRIGHT]      = {   0,   2, 1, false },
    };
    static const range_t idle_f = { 125, 390, 5, false }, offset_f = { -36, 36, 1, false };
    return f && i == MI_IDLE_TEMP ? &idle_f : f && i == MI_OFFSET ? &offset_f : &c[i];
}
static const int steps[] = { 1, 5, 10 };

const char *menu_name(int i) { return names[i]; }

bool menu_f(const menu_t *m) { return m->val[MI_UNITS] == 1; }

static int step_index(int v) { return v <= 1 ? 0 : v <= 5 ? 1 : 2; }

static int next(int i, int v, int dir, bool f)
{
    const range_t *r = range(i, f);
    if (i == MI_STEP) {
        int k = step_index(v) + dir;
        return steps[k < 0 ? 0 : k > 2 ? 2 : k];
    }
    int lo = r->min, hi = r->max, s = r->step;
    bool timer = i == MI_IDLE_AFTER || i == MI_SLEEP_AFTER;
    if (timer && v == 0) return dir > 0 ? lo : 0;          // currently off
    if (dir > 0) {
        if (v >= hi) return v;
        int k = v - lo;                                    // to the next step, even if the value is between two steps
        int n = lo + (k < 0 ? 0 : (k / s + 1) * s);
        return n > hi ? hi : n;
    }
    if (v > hi) return hi;
    if (v <= lo) return r->off ? 0 : v;
    return lo + (v - lo - 1) / s * s;
}

static void go(menu_t *m, menu_state_t s, int64_t now) { m->state = s; m->t_state = m->t_act = now; }

void menu_init(menu_t *m, int step, int bright, bool f)
{
    memset(m, 0, sizeof *m);
    for (int i = 0; i < MI_IRON_N; i++) m->val[i] = MV_NONE;
    m->val[MI_UNITS] = f;
    m->val[MI_STEP] = steps[step_index(step)];
    m->val[MI_BRIGHT] = bright < 0 || bright > 2 ? 1 : bright;
    m->iron_req = -1;
}

void menu_hold(menu_t *m, int64_t now)
{
    if (m->state == MS_LIST) { m->state = MS_CLOSED; return; }
    if (m->state != MS_CLOSED) {                           // one level back, the edit is dropped
        go(m, m->state == MS_FORGET ? MS_WIFI : MS_LIST, now);
        return;                                            // a write already sent to the iron finishes on its own
    }
    m->sel = m->top = 0;
    m->refresh = true;
    go(m, MS_LIST, now);
}

void menu_turn(menu_t *m, int dir, int64_t now)
{
    m->t_act = now;
    if (m->state == MS_LIST) {
        int s = m->sel + dir;
        m->sel = s < 0 ? 0 : s >= MI_COUNT ? MI_COUNT - 1 : s;
        if (m->sel < m->top) m->top = m->sel;
        if (m->sel >= m->top + ROWS) m->top = m->sel - ROWS + 1;
    } else if (m->state == MS_EDIT) m->edit = next(m->sel, m->edit, dir, menu_f(m));
    else if (m->state == MS_FORGET) m->yes = dir > 0;
}

void menu_click(menu_t *m, int64_t now)
{
    m->t_act = now;
    switch (m->state) {
    case MS_LIST:
        if (m->sel == MI_WIFI) go(m, MS_WIFI, now);
        else if (m->sel == MI_INFO) go(m, MS_INFO, now);
        else if (m->val[m->sel] != MV_NONE) { m->edit = m->val[m->sel]; go(m, MS_EDIT, now); }
        break;
    case MS_EDIT:
        if (m->edit == m->val[m->sel]) go(m, MS_LIST, now);            // nothing was changed
        else if (m->sel < MI_IRON_N) {
            if (m->iron_req >= 0) break;                               // the previous write is still running
            m->iron_req = m->sel; m->iron_val = m->edit;
            go(m, MS_SAVING, now);
        } else {
            m->val[m->sel] = m->edit;
            m->save_cfg = true;
            if (m->sel == MI_UNITS) {                      // these numbers were in the old units, read them again
                m->val[MI_IDLE_TEMP] = m->val[MI_OFFSET] = MV_NONE;
                m->refresh = true;
            }
            go(m, MS_LIST, now);
        }
        break;
    case MS_RESULT:
    case MS_INFO:   go(m, MS_LIST, now); break;
    case MS_WIFI:   m->yes = false; go(m, m->has_net ? MS_FORGET : MS_LIST, now); break;
    case MS_FORGET:
        if (m->yes) { m->forget = true; go(m, MS_WIFI, now); }
        else go(m, MS_LIST, now);
        break;
    default: break;
    }
}

void menu_result(menu_t *m, bool ok, int64_t now)
{
    if (m->state == MS_SAVING) { m->ok = ok; go(m, MS_RESULT, now); }
}

void menu_iron_lost(menu_t *m, int64_t now)
{
    for (int i = 0; i < MI_IRON_N; i++) m->val[i] = MV_NONE;
    m->iron_req = -1;
    if (m->state == MS_SAVING) menu_result(m, false, now);
    else if (m->state == MS_EDIT && m->sel < MI_IRON_N) go(m, MS_LIST, now);
}

void menu_tick(menu_t *m, int64_t now)
{
    if (m->state == MS_CLOSED) return;
    if (m->state == MS_SAVING) { if (now - m->t_state > SAVE_MS) menu_result(m, false, now); return; }
    if (m->state == MS_RESULT) { if (now - m->t_state > (m->ok ? OK_MS : FAIL_MS)) go(m, MS_LIST, now); return; }
    bool view = m->state == MS_WIFI || m->state == MS_INFO;
    if (now - m->t_act > (view ? MENU_VIEW_MS : MENU_IDLE_MS)) m->state = MS_CLOSED;
}

int menu_bright(const menu_t *m) { return m->state == MS_EDIT && m->sel == MI_BRIGHT ? m->edit : m->val[MI_BRIGHT]; }

void menu_text(int i, int v, bool f, char *o, size_t cap)
{
    static const char *const br[] = { "Low", "Mid", "High" };
    const char u = f ? 'F' : 'C';
    o[0] = 0;
    if (i >= MI_VALUES) return;
    if (v == MV_NONE) snprintf(o, cap, "--");
    else if (i == MI_IDLE_AFTER || i == MI_SLEEP_AFTER) { if (v) snprintf(o, cap, "%ds", v); else snprintf(o, cap, "Off"); }
    else if (i == MI_OFFSET) snprintf(o, cap, v ? "%+d%c" : "%d%c", v, u);
    else if (i == MI_UNITS) snprintf(o, cap, v ? "F" : "C");
    else if (i == MI_BRIGHT) snprintf(o, cap, "%s", br[v < 0 || v > 2 ? 1 : v]);
    else snprintf(o, cap, "%d%c", v, u);
}

int menu_percent(int i, int v, bool f)
{
    const range_t *r = range(i, f);
    if (i == MI_STEP) return step_index(v) * 50;
    int lo = r->min - (r->off ? r->step : 0), hi = r->max;
    if (r->off && v == 0) v = lo;
    int p = (v - lo) * 100 / (hi - lo);
    return p < 0 ? 0 : p > 100 ? 100 : p;
}
