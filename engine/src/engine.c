#include "engine.h"
#include "mem.h"

void engine_init(show_engine_t *e)
{
    memset(e, 0, sizeof(*e));
    INIT_LIST_HEAD(&e->cues);
    e->bpm_milli = DEFAULT_BPM_MILLI;
}

/* ---------------------------------------------------------------- tempo */

static uint32_t bpm_clamp(uint32_t b)
{
    return b < BPM_MIN_MILLI ? BPM_MIN_MILLI : b > BPM_MAX_MILLI ? BPM_MAX_MILLI : b;
}

double engine_beat(const show_engine_t *e, uint32_t now_ms)
{
    return (double)(int32_t)(now_ms - e->beat_origin) * (double)e->bpm_milli / 60000000.0;
}

/* beats x 1000 at now, by the current tempo (negative before the origin) */
static int64_t beat_milli(const show_engine_t *e, uint32_t now_ms)
{
    return (int64_t)(int32_t)(now_ms - e->beat_origin) * (int64_t)e->bpm_milli / 60000;
}

/* move the origin so that the beat count at now is b (x 1000) at tempo bpm */
static void beat_place(show_engine_t *e, int64_t b, uint32_t bpm, uint32_t now_ms)
{
    e->bpm_milli = bpm;
    e->beat_origin = now_ms - (uint32_t)(b * 60000 / (int64_t)bpm);
}

void engine_set_bpm(show_engine_t *e, uint32_t bpm_milli, uint32_t now_ms)
{
    beat_place(e, beat_milli(e, now_ms), bpm_clamp(bpm_milli), now_ms);
}

void engine_tap(show_engine_t *e, uint32_t now_ms)
{
    if (e->n_taps && (int32_t)(now_ms - e->taps[e->n_taps - 1]) > TAP_RESET_MS)
        e->n_taps = 0;
    int first = e->n_taps == 0;
    if (e->n_taps == TAP_MAX)
    {
        memmove(e->taps, e->taps + 1, sizeof(e->taps[0]) * (TAP_MAX - 1));
        e->n_taps--;
    }
    e->taps[e->n_taps++] = now_ms;
    uint32_t bpm = e->bpm_milli;
    if (e->n_taps >= 2)
    {
        uint32_t span = now_ms - e->taps[0];
        if (span)
            bpm = bpm_clamp((uint32_t)(60000000ull * (uint32_t)(e->n_taps - 1) / span));
    }
    /* this tap is a beat: round the count to it (to a bar on the first tap) */
    int64_t b = beat_milli(e, now_ms), unit = first ? 4000 : 1000;
    int64_t k = b >= 0 ? (b + unit / 2) / unit : -((-b + unit / 2) / unit);
    beat_place(e, k * unit, bpm, now_ms);
}

static void cue_free(cue_t *c)
{
    if (c->vals)
        kfree(c->vals);
    engine_cue_fx_free(c);
    kfree(c);
}

void engine_reset(show_engine_t *e)
{
    /* keep the Lua state (a mirror resets on every sync); drop its scripts */
    engine_fx_clear_all(e);
    struct fxvm *vm = e->vm;
    for (uint32_t i = 1; i <= MAX_CHAN; i++)
        if (e->chan[i])
            kfree(e->chan[i]);
    struct list_head *pos = e->cues.next;
    while (pos != &e->cues)
    {
        cue_t *c = container_of(pos, cue_t, list);
        pos = pos->next;
        cue_free(c);
    }
    engine_init(e);
    e->vm = vm;
}

const fixture_type_t *engine_dev_type(const show_engine_t *e, const device_t *d)
{
    if (!d || d->type == 0 || d->type > MAX_TYPE || !e->types[d->type].defined)
        return 0;
    return &e->types[d->type];
}

int engine_has_wheel(const fixture_type_t *t)
{
    return t && t->wheel_offset && t->n_wheel;
}

int engine_has_prop(const fixture_type_t *t, prop_t p)
{
    if (!t)
        return 0;
    if (t->offset[p])
        return 1;
    return (p == P_RED || p == P_GREEN || p == P_BLUE || p == P_WHITE) && engine_has_wheel(t);
}

/* Scale so the largest component is 255: compare hue and saturation, not
 * brightness (a wheel cannot dim). Black counts as white (open). */
static void normalize(uint32_t c[3])
{
    uint32_t m = c[0] > c[1] ? c[0] : c[1];
    if (c[2] > m)
        m = c[2];
    for (int k = 0; k < 3; k++)
        c[k] = m ? c[k] * 255u / m : 255u;
}

int engine_wheel_pick(const fixture_type_t *t, const device_t *d)
{
    if (!engine_has_wheel(t))
        return -1;
    /* an effect's color wins over the fade target */
#define WHEEL_SRC(p) ((d->fx_mask & (1u << (p))) ? d->fx_val[p] : engine_target(d, (p)))
    uint32_t want[3], w = WHEEL_SRC(P_WHITE);
    for (int k = 0; k < 3; k++)
    {
        want[k] = WHEEL_SRC((prop_t)(P_RED + k)) + w;
        if (want[k] > 255)
            want[k] = 255;
    }
    normalize(want);
    int best = 0;
    uint32_t best_d = 0xFFFFFFFFu;
    for (int i = 0; i < t->n_wheel; i++)
    {
        uint32_t have[3] = {t->wheel[i].r, t->wheel[i].g, t->wheel[i].b}, dist = 0;
        normalize(have);
        for (int k = 0; k < 3; k++)
        {
            int32_t diff = (int32_t)have[k] - (int32_t)want[k];
            dist += (uint32_t)(diff * diff);
        }
        if (dist < best_d)
        {
            best_d = dist;
            best = i;
        }
    }
    return best;
}

uint8_t engine_target(const device_t *d, prop_t p)
{
    return (d->fading & (1u << p)) ? d->fade[p].target : d->val[p];
}

static void write_slot(show_engine_t *e, uint32_t slot, uint8_t v)
{
    if (slot >= 1 && slot <= DMX_UNIVERSE)
        e->dmx[slot] = v;
}

void engine_tick(show_engine_t *e, uint32_t now_ms)
{
    e->now_ms = now_ms;
    memset(e->dmx, 0, sizeof(e->dmx));
    if (e->xf_active)
        engine_xf_anchor(e); /* the crossfade's progress is the fader, not the clock */

    /* 1. fades: val[] */
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
    {
        device_t *d = e->chan[c];
        if (!d)
            continue;
        for (uint32_t p = 0; d->fading && p < PROP_COUNT; p++)
        {
            if (!(d->fading & (1u << p)))
                continue;
            fade_t *f = &d->fade[p];
            if ((int32_t)(now_ms - f->end_ms) >= 0)
            {
                d->val[p] = f->target;
                d->fading &= ~(1u << p);
            }
            else
            {
                uint32_t total = f->end_ms - f->start_ms;
                uint32_t done = now_ms - f->start_ms;
                int32_t delta = (int32_t)f->target - (int32_t)f->start;
                if (delta >= 0)
                    d->val[p] = f->start + (uint8_t)((uint32_t)delta * done / total);
                else
                    d->val[p] = f->start - (uint8_t)((uint32_t)(-delta) * done / total);
            }
        }
    }

    /* 2. effects on top: fx_val[] (every FX_PERIOD_MS) */
    if (e->n_fxi)
        engine_fx_tick(e);
    else
        for (uint32_t c = 1; c <= MAX_CHAN; c++)
            if (e->chan[c])
                e->chan[c]->fx_mask = 0;

    /* 3. output */
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
    {
        device_t *d = e->chan[c];
        if (!d)
            continue;
        const fixture_type_t *t = engine_dev_type(e, d);
        if (!t)
            continue; // deleted type: ignored in output (E16)
        for (uint32_t i = 0; i < t->n_defaults; i++)
            write_slot(e, d->address + t->defaults[i].offset - 1, t->defaults[i].value);
        for (uint32_t p = 0; p < PROP_COUNT; p++)
            if (t->offset[p])
            {
                uint8_t v = engine_out(d, (prop_t)p);
                /* blackout: the dimmer, or the color of a fixture without one */
                if (e->blackout && (p == P_DIM || (!t->offset[P_DIM] && p <= P_WHITE)))
                    v = 0;
                write_slot(e, d->address + t->offset[p] - 1, v);
            }
        int w = engine_wheel_pick(t, d);
        if (w >= 0)
            write_slot(e, d->address + t->wheel_offset - 1, t->wheel[w].dmx);
    }
    e->dmx[0] = 0;
}

cue_t *engine_find_cue(show_engine_t *e, uint32_t number)
{
    for (struct list_head *pos = e->cues.next; pos != &e->cues; pos = pos->next)
    {
        cue_t *c = container_of(pos, cue_t, list);
        if (c->number == number)
            return c;
        if (c->number > number)
            break;
    }
    return 0;
}

cue_t *engine_next_cue(show_engine_t *e, uint32_t number)
{
    for (struct list_head *pos = e->cues.next; pos != &e->cues; pos = pos->next)
    {
        cue_t *c = container_of(pos, cue_t, list);
        if (c->number > number)
            return c;
    }
    return 0;
}

cue_t *engine_prev_cue(show_engine_t *e, uint32_t number)
{
    cue_t *best = 0;
    for (struct list_head *pos = e->cues.next; pos != &e->cues; pos = pos->next)
    {
        cue_t *c = container_of(pos, cue_t, list);
        if (c->number >= number)
            break;
        best = c;
    }
    return best;
}

uint32_t engine_cue_count(show_engine_t *e)
{
    uint32_t n = 0;
    for (struct list_head *pos = e->cues.next; pos != &e->cues; pos = pos->next)
        n++;
    return n;
}

int engine_is_modified(const show_engine_t *e)
{
    if (e->fx_manual)
        return 1;
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
        if (e->chan[c] && e->chan[c]->manual)
            return 1;
    return 0;
}

int engine_is_selected(const show_engine_t *e, uint32_t chan)
{
    for (uint32_t i = 0; i < e->sel_n; i++)
        if (e->sel[i] == chan)
            return 1;
    return 0;
}

/* ---------------- mutators ---------------- */

void engine_set_selection(show_engine_t *e, const uint16_t *chans, uint32_t n)
{
    if (n > MAX_CHAN)
        n = MAX_CHAN;
    for (uint32_t i = 0; i < n; i++)
        e->sel[i] = chans[i];
    e->sel_n = n;
}

void engine_set_prop(show_engine_t *e, uint32_t chan, prop_t p, uint8_t value, uint32_t time_ms, int manual)
{
    device_t *d = e->chan[chan];
    if (!d)
        return;
    if (time_ms == 0)
    {
        d->val[p] = value;
        d->fading &= ~(1u << p);
    }
    else
    {
        d->fade[p].start = d->val[p];
        d->fade[p].target = value;
        d->fade[p].start_ms = e->now_ms;
        d->fade[p].end_ms = e->now_ms + time_ms;
        d->fading |= (1u << p);
    }
    if (manual)
        d->manual |= (1u << p);
    else
        d->manual &= ~(1u << p);
}

static void insert_sorted(show_engine_t *e, cue_t *c)
{
    struct list_head *pos;
    for (pos = e->cues.next; pos != &e->cues; pos = pos->next)
        if (container_of(pos, cue_t, list)->number > c->number)
            break;
    /* insert before pos */
    list_add_tail(&c->list, pos);
}

/* Fill c->vals with a snapshot of every patched channel x every mapped prop. */
static int snapshot(show_engine_t *e, cue_t *c)
{
    uint32_t n = 0;
    for (uint32_t ch = 1; ch <= MAX_CHAN; ch++)
    {
        const fixture_type_t *t = engine_dev_type(e, e->chan[ch]);
        for (uint32_t p = 0; t && p < PROP_COUNT; p++)
            if (engine_has_prop(t, (prop_t)p))
                n++;
    }
    cue_val_t *vals = 0;
    if (n)
    {
        vals = (cue_val_t *)kalloc(n * sizeof(cue_val_t));
        if (!vals)
            return -1;
    }
    uint32_t i = 0;
    for (uint32_t ch = 1; ch <= MAX_CHAN; ch++)
    {
        device_t *d = e->chan[ch];
        const fixture_type_t *t = engine_dev_type(e, d);
        for (uint32_t p = 0; t && p < PROP_COUNT; p++)
        {
            if (!engine_has_prop(t, (prop_t)p))
                continue;
            vals[i].chan = ch;
            vals[i].prop = p;
            vals[i].value = engine_target(d, (prop_t)p);
            i++;
        }
    }
    if (c->vals)
        kfree(c->vals);
    c->vals = vals;
    c->n_vals = n;
    return 0;
}

static void clear_manual(show_engine_t *e)
{
    for (uint32_t ch = 1; ch <= MAX_CHAN; ch++)
        if (e->chan[ch])
            e->chan[ch]->manual = 0;
}

int engine_record(show_engine_t *e, uint32_t number, uint32_t time_ms)
{
    cue_t *c = engine_find_cue(e, number);
    if (!c)
    {
        c = (cue_t *)kalloc(sizeof(cue_t));
        if (!c)
            return -1;
        memset(c, 0, sizeof(*c));
        c->number = number;
        insert_sorted(e, c);
    }
    c->time_ms = time_ms;
    if (snapshot(e, c) < 0 || engine_fx_snapshot(e, c) < 0)
        return -1;
    clear_manual(e);
    e->fx_manual = 0;
    e->current_cue = number;
    return 0;
}

int engine_update(show_engine_t *e, uint32_t number)
{
    cue_t *c = engine_find_cue(e, number);
    if (!c)
        return -1;
    return engine_record(e, number, c->time_ms);
}

void engine_goto(show_engine_t *e, cue_t *cue, uint32_t time_ms)
{
    if (e->xf_active)
        engine_xf_freeze(e); /* a Goto takes over from a crossfade, where it is */
    for (uint32_t i = 0; i < cue->n_vals; i++)
    {
        cue_val_t *v = &cue->vals[i];
        if (v->chan == 0 || v->chan > MAX_CHAN || v->prop >= PROP_COUNT)
            continue;
        device_t *d = e->chan[v->chan];
        const fixture_type_t *t = engine_dev_type(e, d);
        if (!engine_has_prop(t, (prop_t)v->prop))
            continue;
        engine_set_prop(e, v->chan, (prop_t)v->prop, v->value, time_ms, 0);
    }
    engine_fx_goto(e, cue, time_ms);
    e->current_cue = cue->number;
}

void engine_delete_cue(show_engine_t *e, uint32_t number)
{
    cue_t *c = engine_find_cue(e, number);
    if (!c)
        return;
    list_del(&c->list);
    cue_free(c);
    if (e->current_cue == number)
        e->current_cue = CUE_NONE;
}

void engine_move_cue(show_engine_t *e, uint32_t from, uint32_t to)
{
    cue_t *c = engine_find_cue(e, from);
    if (!c || from == to)
        return;
    cue_t *dst = engine_find_cue(e, to);
    if (dst)
    {
        list_del(&dst->list);
        cue_free(dst);
    }
    list_del(&c->list);
    c->number = to;
    insert_sorted(e, c);
    if (e->current_cue == from)
        e->current_cue = to;
}

int engine_copy_cue(show_engine_t *e, uint32_t from, uint32_t to)
{
    cue_t *src = engine_find_cue(e, from);
    if (!src || from == to)
        return 0;
    cue_val_t *vals = 0;
    if (src->n_vals)
    {
        vals = (cue_val_t *)kalloc(src->n_vals * sizeof(cue_val_t));
        if (!vals)
            return -1;
        memcpy(vals, src->vals, src->n_vals * sizeof(cue_val_t));
    }
    cue_t *dst = engine_find_cue(e, to);
    if (!dst)
    {
        dst = (cue_t *)kalloc(sizeof(cue_t));
        if (!dst)
        {
            if (vals)
                kfree(vals);
            return -1;
        }
        memset(dst, 0, sizeof(*dst));
        dst->number = to;
        insert_sorted(e, dst);
    }
    if (engine_cue_fx_copy(dst, src) < 0)
    {
        if (vals)
            kfree(vals);
        return -1;
    }
    if (dst->vals)
        kfree(dst->vals);
    dst->vals = vals;
    dst->n_vals = src->n_vals;
    dst->time_ms = src->time_ms;
    return 0;
}

int engine_patch(show_engine_t *e, uint32_t chan, uint32_t type, uint32_t address)
{
    device_t *d = e->chan[chan];
    if (!d)
    {
        d = (device_t *)kalloc(sizeof(device_t));
        if (!d)
            return -1;
        memset(d, 0, sizeof(*d));
        e->chan[chan] = d;
    }
    d->type = type;
    d->address = address;
    return 0;
}

void engine_unpatch(show_engine_t *e, uint32_t chan)
{
    if (!e->chan[chan])
        return;
    kfree(e->chan[chan]);
    e->chan[chan] = 0;
    uint32_t j = 0;
    for (uint32_t i = 0; i < e->sel_n; i++)
        if (e->sel[i] != chan)
            e->sel[j++] = e->sel[i];
    e->sel_n = j;
}

/* ---------------- formatting ---------------- */

static char *put_u(char *o, uint32_t v)
{
    char tmp[11];
    int n = 0;
    do
    {
        tmp[n++] = '0' + v % 10;
        v /= 10;
    } while (v);
    while (n)
        *o++ = tmp[--n];
    return o;
}

void cue_format(uint32_t number, char *out)
{
    uint32_t x = number / 1000000u, y = (number / 1000u) % 1000u, z = number % 1000u;
    char *o = put_u(out, x);
    if (y || z)
    {
        *o++ = '.';
        o = put_u(o, y);
    }
    if (z)
    {
        *o++ = '.';
        o = put_u(o, z);
    }
    *o = 0;
}

/* ---- manual crossfade ---- */

static int xf_fade(const fade_t *f, uint32_t start)
{
    return f->start_ms == start && f->end_ms == start + XF_SPAN_MS;
}

void engine_xf_anchor(show_engine_t *e)
{
    uint32_t to = e->now_ms - (uint32_t)e->xf_pos * (XF_SPAN_MS / 1000u);
    uint32_t from = e->xf_start;
    if (to == from)
        return;
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
    {
        device_t *d = e->chan[c];
        for (uint32_t p = 0; d && d->fading && p < PROP_COUNT; p++)
            if ((d->fading & (1u << p)) && xf_fade(&d->fade[p], from))
            {
                d->fade[p].start_ms = to;
                d->fade[p].end_ms = to + XF_SPAN_MS;
            }
    }
    engine_fx_xf_anchor(e, from, to);
    e->xf_start = to;
}

void engine_xf_freeze(show_engine_t *e)
{
    if (!e->xf_active)
        return;
    engine_xf_anchor(e);
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
    {
        device_t *d = e->chan[c];
        for (uint32_t p = 0; d && d->fading && p < PROP_COUNT; p++)
            if ((d->fading & (1u << p)) && xf_fade(&d->fade[p], e->xf_start))
            {
                /* where the fader left it */
                fade_t *f = &d->fade[p];
                int32_t delta = (int32_t)f->target - (int32_t)f->start;
                d->val[p] = (uint8_t)((int32_t)f->start + delta * (int32_t)e->xf_pos / 1000);
                d->fading &= ~(1u << p);
            }
    }
    engine_fx_xf_freeze(e, e->xf_start);
    e->xf_active = 0;
}

int engine_xfade(show_engine_t *e, uint32_t dir, uint32_t pos)
{
    if (pos > 1000)
        pos = 1000;
    if (!e->xf_active)
    {
        if (pos == 0)
            return 0;
        cue_t *c = dir ? engine_prev_cue(e, e->current_cue) : engine_next_cue(e, e->current_cue);
        if (!c)
            return -1;
        uint32_t from = e->current_cue;
        engine_goto(e, c, XF_SPAN_MS); /* its fades start now, span XF_SPAN_MS */
        e->xf_active = 1;
        e->xf_dir = (uint8_t)(dir ? 1 : 0);
        e->xf_from_cue = from;
        e->xf_start = e->now_ms;
        e->xf_pos = 0;
    }
    e->xf_pos = (uint16_t)pos;
    engine_xf_anchor(e);
    if (pos == 1000)
        e->xf_active = 0; /* the fades end at now: the next tick lands them */
    return 0;
}
