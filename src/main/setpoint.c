#include "setpoint.h"
#include <math.h>
#include <stdlib.h>

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

int sp_min(bool f) { return f ? 395 : 200; }                   // in °F, kept just inside the same 200-420 °C
int sp_max(bool f) { return f ? 785 : 420; }

int deg_show(float c, bool f) { return (int)lroundf(f ? c * 9 / 5 + 32 : c); }

int deg_iron(int v, bool f, char iron)
{
    if (f == (iron == 'F')) return v;
    return (int)lroundf(f ? (v - 32) * 5 / 9.0f : v * 9 / 5.0f + 32);
}

int diff_show(int v, bool f, char iron)
{
    if (f == (iron == 'F')) return v;
    return (int)lroundf(f ? v * 9 / 5.0f : v * 5 / 9.0f);
}

int diff_iron(int v, bool f, char iron)
{
    if (f == (iron == 'F')) return v;
    return (int)lroundf(f ? v * 5 / 9.0f : v * 9 / 5.0f);
}

void sp_reset(setpoint_t *s) { *s = (setpoint_t){ .f = s->f, .t_turn = -100000, .t_reject = -100000 }; }

void sp_units(setpoint_t *s, bool f)
{
    if (s->f == f) return;
    s->f = f;
    s->known = s->pending = false;                             // read again at the next poll
    s->t_turn = -100000;
}

bool sp_turn(setpoint_t *s, int steps, int size, int64_t now)
{
    if (!s->known || !steps) return false;
    int t = s->target;
    if (t % size) {                                            // align to the step grid
        if (steps > 0) { t += size - t % size; steps--; }
        else           { t -= t % size; steps++; }
    }
    s->target = clampi(t + steps * size, sp_min(s->f), sp_max(s->f));
    s->t_turn = now;
    s->tries = 0;
    s->pending = s->target != s->actual;
    return true;
}

bool sp_due(const setpoint_t *s, int64_t now)
{
    return s->known && s->pending && now - s->t_turn >= SP_SEND_MS;
}

void sp_sent(setpoint_t *s) { s->tries++; }

// Station in °F, iron in °C (or the other way round): 650 °F is sent as 343 °C and comes back as 649 °F.
// Such a 1 degree difference is not shown, the screen keeps what the user chose.
void sp_report(setpoint_t *s, int sent, float active_c, int64_t now)
{
    bool exact = s->f == (s->iron == 'F');
    int a = deg_show(active_c, s->f), raw = a;
    if (!exact && s->known && abs(a - s->target) <= 1) a = s->target;
    if (!exact && !s->known) {                                 // 649 was almost certainly 650
        int r = (a + 2) / 5 * 5;
        if (abs(a - r) <= 1) a = r;
    }
    s->actual = raw;
    if (!s->known) { s->known = true; s->target = a; s->pending = false; return; }
    if (!s->pending) {                                         // it may have been changed from a computer
        if (now - s->t_turn >= SP_SEND_MS) s->target = a;
        return;
    }
    // A 1 degree difference is forgiven only after sending, otherwise a click with step 1 would be lost
    if ((exact && a == s->target) || (abs(a - s->target) <= 1 && sent == s->target)) { s->target = a; s->pending = false; return; }
    if (sent && sent == s->target && s->tries >= SP_TRIES) {   // not accepted: show the real value
        s->target = a; s->pending = false; s->t_reject = now;
    }
}
