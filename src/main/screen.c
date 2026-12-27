#include "screen.h"

void screen_init(screen_t *s, int64_t now)
{
    s->t_active = now;
    s->t_wake = now - WAKE_MS;
    s->off = false;
}

bool screen_input(screen_t *s, int64_t now)
{
    s->t_active = now;
    if (s->off) { s->off = false; s->t_wake = now; }
    return now - s->t_wake >= WAKE_MS;
}

screen_level_t screen_tick(screen_t *s, bool active, bool hot, int64_t now)
{
    if (active) { s->t_active = now; s->off = false; }
    int64_t idle = now - s->t_active;
    if (idle > OFF_MS && !hot) s->off = true;              // stays off until something happens
    return s->off ? SCR_OFF : idle > DIM_MS ? SCR_DIM : SCR_ON;
}
