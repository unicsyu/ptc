/*
 * Live operations: what a control surface does to the show (engine.h LO_*).
 * The same records run on the Pi (LM_OP) and on the host's mirror, so a
 * fader feels immediate on screen while the Pi catches up.
 */
#include "engine.h"

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static void select_toggle(show_engine_t *e, uint16_t chan)
{
    uint16_t sel[MAX_CHAN];
    uint32_t n = 0;
    int was = 0;
    for (uint32_t i = 0; i < e->sel_n; i++)
        if (e->sel[i] == chan)
            was = 1;
        else
            sel[n++] = e->sel[i];
    if (!was && n < MAX_CHAN)
        sel[n++] = chan;
    engine_set_selection(e, sel, n);
}

int engine_op(show_engine_t *e, const uint8_t *op, uint32_t len)
{
    if (len < 1)
        return -1;
    switch (op[0])
    {
    case LO_LEVEL:
    {
        if (len < 4)
            return -1;
        uint16_t chan = rd16(op + 1);
        if (chan < 1 || chan > MAX_CHAN || !e->chan[chan])
            return -1;
        if (!engine_has_prop(engine_dev_type(e, e->chan[chan]), P_DIM))
            return -1;
        engine_set_prop(e, chan, P_DIM, op[3], 0, 1);
        break;
    }
    case LO_SELECT:
    {
        if (len < 4)
            return -1;
        uint16_t chan = rd16(op + 1);
        if (chan < 1 || chan > MAX_CHAN)
            return -1;
        if (op[3])
            select_toggle(e, chan);
        else
            engine_set_selection(e, &chan, 1);
        break;
    }
    case LO_XFADE:
        if (len < 4)
            return -1;
        if (engine_xfade(e, op[1], rd16(op + 2)) < 0)
            return -1;
        break;
    case LO_BLACKOUT:
        if (len < 2)
            return -1;
        e->blackout = op[1] ? 1 : 0;
        break;
    case LO_NUDGE:
    {
        if (len < 4 || op[1] >= PROP_COUNT)
            return -1;
        prop_t p = (prop_t)op[1];
        int32_t delta = (int16_t)rd16(op + 2);
        for (uint32_t i = 0; i < e->sel_n; i++)
        {
            device_t *d = e->chan[e->sel[i]];
            if (!d || !engine_has_prop(engine_dev_type(e, d), p))
                continue;
            int32_t v = (int32_t)engine_target(d, p) + delta;
            engine_set_prop(e, e->sel[i], p, (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v), 0, 1);
        }
        break;
    }
    case LO_TAP:
        engine_tap(e, e->now_ms);
        break;
    case LO_BPM:
        if (len < 5)
            return -1;
        engine_set_bpm(e, (uint32_t)op[1] | (uint32_t)op[2] << 8 | (uint32_t)op[3] << 16 | (uint32_t)op[4] << 24,
                       e->now_ms);
        break;
    default:
        return -1;
    }
    e->version++;
    return 0;
}
